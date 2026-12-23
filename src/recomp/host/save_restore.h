/*
 * save_restore.h - put a backup back where it came from (issue #36).
 * See docs/SAVE_MANAGER.md.
 */
#ifndef LOVELOCK_SAVE_RESTORE_H
#define LOVELOCK_SAVE_RESTORE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Write the planet in FROM to the file TO.  A file that is there is backed up
 * first, also when the player has turned backups off; if that fails, nothing is
 * replaced.  Never writes to the game folder, nor a file the game cannot load.
 * Returns 1, or 0 with a sentence for the player. */
int save_restore(const char *from, const char *to, const char *game_dir,
                 char *err, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_RESTORE_H */
