/*
 * save_bundle.h - planets and backups in one file, to move them to another
 * computer or to share them (issue #39).  The format is in docs/SAVE_BUNDLES.md.
 *
 * The .pla files in a bundle are the unchanged bytes of the game.  A bundle comes
 * from somewhere else, so save_bundle_read() trusts nothing in it: it either
 * accepts every byte or refuses the whole file, before anything is written.
 * Importing never replaces a file unless the player chose that, and then makes a
 * backup first.  Paths are UTF-8.
 */
#ifndef LOVELOCK_SAVE_BUNDLE_H
#define LOVELOCK_SAVE_BUNDLE_H

#include "pla_file.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAVE_BUNDLE_VERSION 1
#define SAVE_BUNDLE_MAX     1000        /* files */
#define SAVE_BUNDLE_NAME    101         /* a file name with its NUL */
#define SAVE_BUNDLE_EXT     ".zip"

typedef enum SaveBundleKind {
    SAVE_BUNDLE_PLANET = 0,             /* SAVE_DIR_PLAYER */
    SAVE_BUNDLE_BACKUP,                 /* SAVE_DIR_BACKUPS */
    SAVE_BUNDLE_KINDS
} SaveBundleKind;

typedef struct SaveBundleItem {
    SaveBundleKind kind;
    char name[SAVE_BUNDLE_NAME];        /* "Earth.pla": safe on every system */
    char planet[PLA_NAME_LEN * 3 + 1];  /* the name inside the file; can be "" */
    int64_t time;                       /* last change, seconds since 1970, UTC */
    int skip;                           /* the caller's: leave this one out */
    uint8_t *data;                      /* PLA_FILE_SIZE bytes the game can load */
} SaveBundleItem;

typedef struct SaveBundle {
    SaveBundleItem *item;
    int count;
} SaveBundle;

SaveBundle *save_bundle_new(void);      /* NULL without memory */
void save_bundle_free(SaveBundle *b);

/* Take the last item out again. */
void save_bundle_drop_last(SaveBundle *b);

/* ---- export -------------------------------------------------------------- */

/* Read a planet file into the bundle.  Returns 1, or 0 with a sentence in err. */
int save_bundle_add(SaveBundle *b, SaveBundleKind kind, const char *path,
                    char *err, size_t err_n);

/* Add every planet file of that kind's folder, by name.  Returns how many files
 * were left out because they cannot be read or loaded; err then has the first one. */
int save_bundle_add_folder(SaveBundle *b, SaveBundleKind kind, char *err, size_t err_n);

/* Write the items without skip to DEST, which appears only when it is complete.
 * An existing file is refused unless replace is set.  Returns 1 or 0. */
int save_bundle_write(const SaveBundle *b, const char *dest, const char *game_dir,
                      int replace, char *err, size_t err_n);

/* ---- import -------------------------------------------------------------- */

/* Read and check a whole bundle.  NULL with a sentence in err if anything about it
 * is wrong. */
SaveBundle *save_bundle_read(const char *path, char *err, size_t err_n);

typedef enum SaveBundleState {
    SAVE_BUNDLE_NEW = 0,
    SAVE_BUNDLE_SAME,                   /* the same file is already there */
    SAVE_BUNDLE_TAKEN                   /* another file has that name */
} SaveBundleState;

SaveBundleState save_bundle_state(const SaveBundleItem *item);

/* What to do when a name is taken. */
typedef enum SaveBundleTaken {
    SAVE_BUNDLE_KEEP_BOTH = 0,          /* import as "Earth (2).pla" */
    SAVE_BUNDLE_LEAVE,                  /* do not import that file */
    SAVE_BUNDLE_REPLACE,                /* back up the old file, then replace it;
                                         * backups are kept both */
    SAVE_BUNDLE_CHOICES
} SaveBundleTaken;

typedef struct SaveBundleResult {
    int copied;                         /* includes renamed and replaced */
    int renamed, replaced;
    int same, left;                     /* not copied: already there; name taken */
    int failed;
    char first[400];                    /* why the first one failed */
} SaveBundleResult;

/* Copy one item to its folder and count it in r, which starts zeroed.  Does nothing
 * for an item with skip.  Never writes to game_dir, not even through a link. */
void save_bundle_import(const SaveBundleItem *item, SaveBundleTaken taken,
                        const char *game_dir, SaveBundleResult *r);

/* One line for the player. */
void save_bundle_result_text(const SaveBundleResult *r, char *out, size_t n);

/* ---- command line -------------------------------------------------------- */

typedef struct SaveBundleCli {
    const char *export_to, *import_from;    /* absolute; one is set */
    const char *const *planet;              /* only these; count 0 = all */
    int planets;
    int with_backups, dry_run;
    int taken;                              /* SaveBundleTaken, or -1 = stop */
} SaveBundleCli;

/* Prints to stdout and stderr.  Returns the exit code: 0 done, 1 failed or refused,
 * 3 nothing copied because names are taken. */
int save_bundle_cli(const SaveBundleCli *c, const char *game_dir);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_BUNDLE_H */
