/*
 * file_assoc.h - open .pla files with Lovelock from the desktop (issue #37).
 *
 * Off until the player turns it on, for this user only, and it can be undone.
 * Windows: keys under HKEY_CURRENT_USER\Software\Classes.  Linux and other systems
 * that follow freedesktop.org: a .desktop file and a file type in the user's data
 * folder.  Elsewhere it is not available.
 *
 * Undo takes back only what is ours.  If the player has since chosen another program
 * for .pla files, that stays.
 */
#ifndef LOVELOCK_FILE_ASSOC_H
#define LOVELOCK_FILE_ASSOC_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum FileAssocState {
    FILE_ASSOC_UNAVAILABLE = 0,
    FILE_ASSOC_OFF,
    FILE_ASSOC_ON,
    FILE_ASSOC_OTHER            /* set up for another copy or other folders */
} FileAssocState;

/* What to start.  Absolute UTF-8 paths; NULL leaves the option out. */
typedef struct FileAssocCommand {
    const char *exe, *prefs, *data_dir, *game_dir;
} FileAssocCommand;

typedef struct FileAssocProvider {
    FileAssocState (*state)(void *user);
    int (*set)(void *user, int on, char *err, size_t errsz);    /* 0, or -1 + err */
    void *user;
} FileAssocProvider;

/* Until one of these is called, nothing is available and nothing is touched. */
void file_assoc_use(const FileAssocProvider *p);        /* copied; NULL = none */
void file_assoc_use_desktop(const FileAssocCommand *c); /* exe NULL = this program */

FileAssocState file_assoc_state(void);
int file_assoc_set(int on, char *err, size_t errsz);

/* ---- the parts, for file_assoc.c and its tests -------------------------- */

/* The command line for the registry, or the Exec value of a .desktop file.  Returns 0
 * if a path cannot be written there. */
int file_assoc_windows_command(const FileAssocCommand *c, char *out, size_t n);
int file_assoc_xdg_exec(const FileAssocCommand *c, char *out, size_t n);

/* Registry access below Software\Classes.  name "" is the default value. */
typedef struct FileAssocRegistry {
    int (*get)(void *user, const char *key, const char *name, char *out, size_t n);
                                                        /* 1, or 0 if absent */
    int (*set)(void *user, const char *key, const char *name, const char *value);
    void (*remove_value)(void *user, const char *key, const char *name);
    void (*remove_empty_key)(void *user, const char *key);
    void (*changed)(void *user);
    void *user;
} FileAssocRegistry;

FileAssocState file_assoc_registry_state(const FileAssocRegistry *r,
                                         const FileAssocCommand *c);
int file_assoc_registry_set(const FileAssocRegistry *r, const FileAssocCommand *c, int on);

/* data_home: ~/.local/share.  update runs a desktop tool on a folder; if it is missing,
 * that is no error, since most desktops notice new files by themselves. */
typedef void (*FileAssocUpdate)(const char *tool, const char *dir);
FileAssocState file_assoc_xdg_state(const char *data_home, const FileAssocCommand *c);
int file_assoc_xdg_set(const char *data_home, const FileAssocCommand *c, int on,
                       FileAssocUpdate update);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_FILE_ASSOC_H */
