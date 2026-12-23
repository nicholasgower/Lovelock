/*
 * map_undo.h - experimental undo and redo for land painted, raised or lowered in
 * the Edit window (issue #56).  See docs/MAP_UNDO.md.
 *
 * One entry is one stroke: button down to button up.  The game's own edit
 * function runs unchanged; the cells it changed are found by comparing its grids
 * before and after.  Undo and redo write those cells back from the main loop,
 * between simulation steps, and only where nothing has changed them since.
 *
 * Off by default.  While off, it keeps no state and changes nothing.
 */
#ifndef LOVELOCK_MAP_UNDO_H
#define LOVELOCK_MAP_UNDO_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct CPU;

/* Strokes remembered; the oldest is dropped. */
#define MAP_UNDO_MAX 32

/* Turning it off forgets everything. */
void map_undo_enable(int on);

/* A shortcut was pressed.  Only queues, so it is safe in the input pump. */
void map_undo_request(int redo);

/* What to tell the player, in UTF-8, or NULL.  Call from the UI poll; each text is
 * returned once. */
const char *map_undo_take_notice(void);

/* ---- driven by the runtime ---------------------------------------------- */

/* Entry of a function in g_observed_fns.  Returns 1 if the function has been run
 * and must not run again. */
int map_undo_guest_enter(struct CPU *cpu, const char *fn);
/* The game began to load or start a planet. */
void map_undo_planet_changed(void);

/* For tests. */
int map_undo_count(int redo);
void map_undo_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_MAP_UNDO_H */
