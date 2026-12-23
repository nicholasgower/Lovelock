/*
 * save_ui.h - saves and loads that the player starts from Lovelock instead of
 * the game's File menu: the unsaved-progress questions, status text and the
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

#define SAVE_UI_PAGE "confirm_unsaved"
#define SAVE_UI_SLOTS 3
/* How long a request waits for the game to be ready. */
#define SAVE_UI_WAIT_MS 1500ul

/* Returns 0, or -1 if the page cannot be registered. */
int save_ui_init(HostPages *pages);

/* Load path.  label (UTF-8, copied) is what the player calls it, such as "Slot
 * 1" or a file name.  Returns 0, and tells the player, while another save, load
 * or question is unfinished. */
int save_ui_load(const char *path, const char *label);

/* The same for a file that did not come from a menu of the running game: dropped,
 * --open, or picked from recent planets.  It closes the Lovelock pages, waits as long
 * as the game is busy, also at its title, and leaves the game's copy-protection
 * question to the player.  While it waits, a newer load takes its place. */
int save_ui_open(const char *path, const char *label);

/* Open the game's own Load Planet, for systems without a file window.  Asks the
 * same question first, unless the game will.  Returns 0 like save_ui_load(). */
int save_ui_load_in_game(const struct CPU *cpu);

/* Quick slots 1..SAVE_UI_SLOTS.  For shortcut handlers: they only note what is
 * wanted. */
void save_ui_quick_save(int slot);
void save_ui_quick_load(int slot);

/* ---- leaving with unsaved progress --------------------------------------
 * Save, Don't save or Cancel.  Not for the game's own File > Quit, which asks
 * by itself, or for exits that nobody is there to answer for. */
typedef enum SaveUiLeave { SAVE_UI_CLOSE = 1, SAVE_UI_RESTART } SaveUiLeave;

/* Shows the Save dialog and fills out with a path; FileDialogResult.  title says
 * why the planet's own file is not used, or is NULL. */
typedef int (*SaveUiAskName)(const char *title, char *out, size_t n);
void save_ui_set_ask_name(SaveUiAskName fn);

/* Returns 1 to leave now, because nothing would be lost.  Otherwise returns 0,
 * lets a requested quick-save finish and then asks if progress is still unsaved;
 * does nothing if leaving is already being dealt with. */
int save_ui_may_leave(const struct CPU *cpu, SaveUiLeave how);

/* After save_ui_poll(): how to leave, once the player decided to and any save
 * is safely on disk.  0 = stay. */
SaveUiLeave save_ui_leave_ready(void);

/* Whether leaving began with a save, so that the planet is on disk. */
int save_ui_leave_saved(void);

/* Carry out requests and show results.  Call from the UI poll. */
void save_ui_poll(unsigned long now_ms);

/* Client px rect of a button in the question, for tests: 0 Cancel and 1 Load, or
 * 0 Save, 1 Don't save and 2 Cancel.
 * Returns 0 while it is closed. */
int save_ui_button(int button, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_UI_H */
