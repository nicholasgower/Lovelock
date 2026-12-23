/* Timestamped export files that never replace an existing file. */
#ifndef LOVELOCK_HOST_EXPORT_FILE_H
#define LOVELOCK_HOST_EXPORT_FILE_H

#include <stddef.h>
#include <time.h>

/* Refuse to export into the original game folder.  Returns 0 if DIR may be
 * written, or -1 with a message if it is GAME_DIR or anywhere below it, or if
 * that cannot be determined.  Links, letter case and other spellings of the
 * same folder are resolved.  Both must exist; an empty GAME_DIR allows all. */
int export_dir_check(const char *dir, const char *game_dir,
                     char *err, size_t err_sz);

/* The question behind it, for callers with their own message: 1 if DIR is ROOT or
 * below it, 0 if not, -1 if unknown. */
int export_dir_is_inside(const char *dir, const char *root);

/* Remember what ROOT is, while it is there.  export_dir_was_inside() answers the
 * same question from that when ROOT has gone, such as a pulled USB stick: 1 if
 * DIR is or was in it, 0 if not, -1 if unknown. */
void export_root_remember(const char *root);
int export_dir_was_inside(const char *dir, const char *root);

/* Like export_dir_check(), but creates a missing DIR first, once its parent has passed. */
int export_dir_prepare(const char *dir, const char *game_dir,
                       char *err, size_t err_sz);

#ifdef _WIN32
/* Tests only: 1 = act as if no volume had a drive letter name. */
extern int export_dir_test_nt_names;
#endif

/* Write data to DIR/PREFIX_YYYYMMDD_HHMMSS[_NN].EXT.  The file is created
 * exclusively, and removed again if it cannot be written completely.  Returns 0
 * with the path in out_path, or -1 with a message in err. */
int export_file_write(const char *dir, const char *prefix, const char *ext,
                      time_t when, const void *data, size_t len,
                      char *out_path, size_t out_path_sz,
                      char *err, size_t err_sz);

#endif