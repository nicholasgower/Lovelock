/*
 * save_files.h - copy, rename and remove planet files for the player (issue #34).
 *
 * Nothing here replaces a file, changes what is in one, or touches the original
 * game folder, not even through a link or when Lovelock was started in it.  Only
 * regular .pla files are accepted.  Paths are UTF-8.  See docs/SAVE_MANAGER.md.
 *
 * Functions return 1, or 0 with a sentence for the player in err.
 */
#ifndef LOVELOCK_SAVE_FILES_H
#define LOVELOCK_SAVE_FILES_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Copy FROM into DIR under NAME (without .pla; free text), or "NAME (2)" and so
 * on if that is taken.  The copy appears under its name only when it is complete
 * and the game can load it.  out gets its path. */
int save_file_copy(const char *from, const char *dir, const char *name,
                   const char *game_dir, char *out, size_t n,
                   char *err, size_t err_n);

/* Give a file another name (free text, .pla optional) in the same folder.  out
 * gets the new path. */
int save_file_rename(const char *path, const char *name, const char *game_dir,
                     char *out, size_t n, char *err, size_t err_n);

typedef enum SaveTrashResult {
    SAVE_TRASH_FAILED = 0,      /* the file is still there; see err */
    SAVE_TRASH_DONE,
    SAVE_TRASH_NONE             /* no trash for this file; nothing happened */
} SaveTrashResult;

/* Moves the file at an absolute path to the desktop's trash. */
typedef SaveTrashResult (*SaveTrashFn)(void *user, const char *path,
                                       char *err, size_t err_n);

/* Checks the file, then calls trash; NULL means that there is none. */
SaveTrashResult save_file_trash(const char *path, const char *game_dir,
                                SaveTrashFn trash, void *user,
                                char *err, size_t err_n);

/* Delete for good.  Ask first. */
int save_file_delete(const char *path, const char *game_dir,
                     char *err, size_t err_n);

/* The trash of Windows, and of Linux desktops (freedesktop.org) for files on the
 * same volume as the home folder.  Never deletes a file for good. */
SaveTrashResult save_trash_desktop(void *user, const char *path,
                                   char *err, size_t err_n);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_FILES_H */
