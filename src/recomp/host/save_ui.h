/*
 * save_ui.h - saves and loads that the player starts from Lovelock instead of
 * the game's File menu: the unsaved-progress question, status text and the
 * quick slots in SAVE_DIR_QUICK (issue #31).
 *
 * Every host feature that loads a file for the player calls save_ui_load().
 * It checks the file, asks if there is unsaved progress, and loads.
 */
#ifndef LOVELOCK_SAVE_UI_H
#define LOVELOCK_SAVE_UI_H

#include "host_pages.h"

struct CPU;

#ifdef __cplusplus
extern "C" {
#endif

#define SAVE_UI_PAGE "confirm_load"
#define SAVE_UI_SLOTS 3
/* How long a request waits for the game to be ready. */
#define SAVE_UI_WAIT_MS 1500ul

/* Returns 0, or -1 if the page cannot be registered. */
int save_ui_init(HostPages *pages);

/* Load path.  label (UTF-8, copied) is what the player calls it, such as "Slot
 * 1" or a file name.  Returns 0, and tells the player, while another save, load
 * or question is unfinished. */
int save_ui_load(const char *path, const char *label);

/* Open the game's own Load Planet, for systems without a file window.  Asks the
 * same question first, unless the game will.  Returns 0 like save_ui_load(). */
int save_ui_load_in_game(const struct CPU *cpu);

/* Quick slots 1..SAVE_UI_SLOTS.  For shortcut handlers: they only note what is
 * wanted. */
void save_ui_quick_save(int slot);
void save_ui_quick_load(int slot);

/* Carry out requests and show results.  Call from the UI poll. */
void save_ui_poll(unsigned long now_ms);

/* Client px rect of a button in the question (0 Cancel, 1 Load), for tests.
 * Returns 0 while it is closed. */
int save_ui_button(int button, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_UI_H */
