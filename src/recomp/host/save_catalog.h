/*
 * save_catalog.h - the planet files Lovelock knows about, with what is in them
 * (issue #34).  See docs/SAVE_MANAGER.md.
 *
 * Each kind of save has one source that lists its files.  The built-in sources
 * list the folders of save_paths.h, with what save_index.h knows about the files.
 * A feature that keeps files elsewhere replaces the source of its kind:
 *
 *     static int list(void *user) {
 *         for (...) save_catalog_add(SAVE_KIND_AUTOSAVE, path);
 *         return 0;
 *     }
 *     static const SaveSource src = { SAVE_KIND_AUTOSAVE, list, NULL };
 *     save_catalog_set_source(&src);
 *
 * Everything here only reads.  Paths are UTF-8.  Main thread only.
 */
#ifndef LOVELOCK_SAVE_CATALOG_H
#define LOVELOCK_SAVE_CATALOG_H

#include "pla_file.h"
#include "save_backup.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SaveKind {
    SAVE_KIND_PLANET = 0,       /* the player's own saves */
    SAVE_KIND_QUICK,
    SAVE_KIND_AUTOSAVE,
    SAVE_KIND_BACKUP,
    SAVE_KINDS
} SaveKind;

#define SAVE_MAP_W 128
#define SAVE_MAP_H 64

typedef struct SaveEntry {
    uint32_t id;                /* stays while the file is listed; never 0 */
    SaveKind kind;
    char    *path;
    uint64_t size;
    int64_t  mtime;             /* seconds since 1970 */
    int64_t  when;              /* mtime, or when a copy was made */
    char    *origin;            /* backups: full path of the copied file, or NULL
                                 * if that was not written down */
    SaveBackupWhy why;          /* backups */
    int      online_only;       /* not read, because that would download it */
    int      read;              /* the fields below are known */
    unsigned errors;            /* pla_load_check(); 0 = the game can load it */
    PlaMeta  meta;
    char     planet[PLA_NAME_LEN * 3 + 1];  /* UTF-8, "" if unnamed */
    uint8_t *map;               /* SAVE_MAP_W x SAVE_MAP_H terrain classes of
                                 * map_classes.h, row by row, or NULL */
} SaveEntry;

typedef struct SaveSource {
    SaveKind kind;
    /* Call save_catalog_add() for every file.  Returns 0, or -1 if the place
     * cannot be looked into; a folder that does not exist yet is not an error. */
    int (*list)(void *user);
    void *user;
} SaveSource;

/* Replace the source of its kind; src is copied. */
void save_catalog_set_source(const SaveSource *src);

/* Only from a source's list().  Leaves out anything but .pla files. */
void save_catalog_add(SaveKind kind, const char *path);
/* Add the .pla files of a folder.  Returns like SaveSource.list(). */
int save_catalog_add_folder(SaveKind kind, const char *dir);

/* List all sources again.  current is the file being played, or "": the other
 * planets in its folder are listed too.  Files that did not change keep their id
 * and are not read again. */
#define SAVE_CATALOG_MAX 4000
void save_catalog_scan(const char *current);
/* Read up to max files that have not been read.  Returns how many were read. */
int save_catalog_step(int max);

int save_catalog_count(void);
const SaveEntry *save_catalog_at(int index);        /* in no fixed order */
const SaveEntry *save_catalog_find(uint32_t id);
/* The last scan could not look into the place of this kind. */
int save_catalog_failed(SaveKind kind);
/* It found more than SAVE_CATALOG_MAX files. */
int save_catalog_full(void);

/* Can the game load it?  0 for files that have not been read. */
int save_entry_loadable(const SaveEntry *e);
/* Why not, for the player; "" if it can or if that is not known yet. */
const char *save_entry_problem(const SaveEntry *e);
/* A quick save as "Slot 1", else the file name. */
void save_file_label(const char *path, char *out, size_t n);
/* What the player calls it: "Slot 1", or the file name.  For a backup, that of the
 * file it is a copy of; for an autosave, the name without its date. */
void save_entry_label(const SaveEntry *e, char *out, size_t n);
/* The date in the game, as its title bar shows it.  "" if not readable. */
void save_entry_clock(const SaveEntry *e, char *out, size_t n);
/* The same for any planet that can be read. */
void save_meta_clock(const PlaMeta *m, char *out, size_t n);
/* The planet chosen in the New Planet window. */
const char *save_entry_scenario(const SaveEntry *e);

/* Empty the list and bring back the built-in sources. */
void save_catalog_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_CATALOG_H */
