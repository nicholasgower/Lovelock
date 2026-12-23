/* Read-only look at the game's own windows (docs/GUEST_UI.md, section 2).
 *
 * Reads straight from guest RAM; never writes and never runs guest code. */
#ifndef GUEST_WINDOWS_H
#define GUEST_WINDOWS_H

#include <stddef.h>
#include <stdint.h>

/* Window ids, as far as host features need them. */
enum {
    GUEST_WIN_EDIT = 0,
    GUEST_WIN_MAP = 1,
    GUEST_WIN_GLOBE = 9,
    GUEST_WIN_MODELS = 13,
    GUEST_WIN_AIR_SAMPLE = 14,
    GUEST_WIN_BIOMES = 15,
    GUEST_WIN_LIFE = 16,
    GUEST_WIN_TECHNOLOGY = 17,
    GUEST_WIN_HISTORY = 19,
    GUEST_WIN_REPORT = 21,
    GUEST_WIN_QUESTION = 30,
    GUEST_WINDOWS = 35
};

/* Bit n is set while window n is open.  0 for NULL or short memory. */
uint64_t guest_windows_open(const uint8_t *mem, size_t mem_size);
/* The window in front, or -1. */
int guest_windows_front(const uint8_t *mem, size_t mem_size);
/* Nonzero while a menu is open or the window in front is modal.  The game's
 * message boxes are not windows and leave nothing to check. */
int guest_windows_dialog(const uint8_t *mem, size_t mem_size);

#endif
