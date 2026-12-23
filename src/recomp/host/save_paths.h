/*
 * save_paths.h - where planet saves may go, and what their files are called.
 *
 * Every feature that writes a save, or a copy of one, asks here first.  Paths
 * are UTF-8 (host_path.h).
 */
#ifndef LOVELOCK_SAVE_PATHS_H
#define LOVELOCK_SAVE_PATHS_H

#include <stddef.h>

/* ---- may I write here? -------------------------------------------------- */

/* Refuse the original game folder.  Returns 1 if the file PATH may be written,
 * or 0 with a message.  Links in the path, and PATH itself if it is one, are
 * followed.  The folder need not exist yet: its nearest existing parent decides.
 * An empty GAME_DIR allows all.
 *
 * If the game folder cannot be found any more, such as on a USB stick that was
 * pulled out, what export_root_remember() saw decides.  If that does not show
 * that PATH is in it either, the answer is yes, with a line in the log: losing
 * the player's progress would be worse.
 *
 * One exception: when the current folder is itself in the game folder, relative
 * paths are allowed.  The player started Lovelock there, and its plain names
 * have no other place to go. */
int save_path_check(const char *path, const char *game_dir,
                    char *err, size_t err_n);

/* The same for a folder, creating it and its parents if they are missing.
 * Nothing is created inside the game folder. */
int save_dir_prepare(const char *dir, const char *game_dir,
                     char *err, size_t err_n);

/* ---- locations ---------------------------------------------------------- */

typedef enum {
    SAVE_DIR_PLAYER,        /* the player's own saves: save_dir_set_player(), or
                             * the current folder */
    SAVE_DIR_QUICK,         /* work/quick */
    SAVE_DIR_AUTOSAVES,     /* work/autosaves */
    /* Copies and autosaves stay on this computer: never put these beside the
     * player's saves, which can be in a synced folder. */
    SAVE_DIR_BACKUPS        /* SIMEARTH_BACKUP_DIR, or work/backups */
} SaveDirKind;

/* Relative to the data folder unless the player gave a full path. */
int save_dir_path(SaveDirKind kind, char *out, size_t n);

/* The Save folder setting: an absolute path for SAVE_DIR_PLAYER, or "" for the
 * current folder.  Nothing else moves.  Returns 0 if DIR is too long. */
int save_dir_set_player(const char *dir);

/* A file named NAME (no folder) among the player's own saves: NAME itself without
 * a Save folder.  The folder can be missing; it is never made again, because a
 * drive that is not connected would get a stand-in. */
int save_player_path(const char *name, char *out, size_t n);

/* ---- names -------------------------------------------------------------- */

/* Turn free text into a file name that works on every system: no separators,
 * reserved or control characters, no trailing dot or space, no DOS device name,
 * at most 100 bytes.  The result can be empty. */
void save_name_clean(const char *text, char *out, size_t n);

/* First part of a backup's name: at most 64 of A-Z a-z 0-9 - _ . with every
 * other character as "_". */
void save_backup_stem(const char *path, char *out, size_t n);

/* A new name beside DEST for writing it safely: "~$<name>.<pid>-<n>.lvtmp".
 * Most sync programs skip a name that starts with "~$".  A long file name is
 * shortened to make room. */
int save_temp_name(const char *dest, char *out, size_t n);

/* The process that made a temporary name, or 0 if it is not one. */
long save_temp_name_pid(const char *name);

/* This process, as save_temp_name() writes it. */
long save_current_pid(void);

#endif /* LOVELOCK_SAVE_PATHS_H */
