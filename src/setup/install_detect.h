/*
 * install_detect.h - bounded, read-only search for SimEarth DOS folders.
 *
 * The detector only suggests folders.  It never writes, never opens a network
 * drive, never selects a folder for the user, and has no GUI, builder or guest
 * dependency, so any host front-end can compile it.  The caller's validator
 * and the game's own loaders stay the authority once a folder is confirmed.
 *
 * Searched locations and limits are documented in docs/BUILDER.md.
 */
#ifndef LOVELOCK_INSTALL_DETECT_H
#define LOVELOCK_INSTALL_DETECT_H

#include <stddef.h>

#define INSTALL_DETECT_PATH 2048
#define INSTALL_DETECT_FILES 10
#define INSTALL_DETECT_MAX_CANDIDATES 16

/* Default limits.  Callers and LOVELOCK_DETECT_LIMITS can only lower them. */
#define INSTALL_DETECT_MS 3000           /* whole search */
#define INSTALL_DETECT_DIRS 5000         /* folders listed */
#define INSTALL_DETECT_ENTRIES 200000    /* directory entries read */
#define INSTALL_DETECT_DEPTH 2           /* ordinary levels below a location */
#define INSTALL_DETECT_HINT_DEPTH 6      /* total levels via game-like names */

typedef enum InstallStatus {
    INSTALL_READY = 0,   /* every file present, sizes plausible, validator ok */
    INSTALL_SUSPECT,     /* every file present, but something looks wrong */
    INSTALL_INCOMPLETE   /* required files missing or empty */
} InstallStatus;

typedef enum InstallStop {
    INSTALL_STOP_NONE = 0, INSTALL_STOP_TIME, INSTALL_STOP_FOLDERS,
    INSTALL_STOP_ENTRIES, INSTALL_STOP_CANCELLED
} InstallStop;

typedef struct InstallCandidate {
    char path[INSTALL_DETECT_PATH];
    char source[96];          /* which location it was found under */
    char reason[512];         /* one readable sentence or two */
    InstallStatus status;
    unsigned found_mask;      /* bit i: install_detect_files[i], non-empty */
    unsigned truncated_mask;  /* present but empty or implausibly small */
    int found;
    int missing;
    int location;             /* rank of the location, lower is better */
} InstallCandidate;

typedef struct InstallDetectResult {
    InstallCandidate items[INSTALL_DETECT_MAX_CANDIDATES]; /* best first */
    int count;
    int ready;
    int locations;            /* locations that existed and were searched */
    int folders;
    int entries;
    int elapsed_ms;
    InstallStop stop;
} InstallDetectResult;

/* Same contract as builder_validate_game(): 0 = usable, else a reason. */
typedef int (*InstallValidateFn)(const char *dir, unsigned *mask,
                                 char *reason, size_t reasonsz);

typedef struct InstallDetectOptions {
    const char *program_dir;     /* searched as "next to Lovelock", or NULL */
    const char *only_root;       /* search just this folder, or NULL */
    InstallValidateFn validate;  /* or NULL */
    volatile int *cancel;        /* set nonzero from another thread, or NULL */
} InstallDetectOptions;

/* Required files, in builder checklist order. */
extern const char *const install_detect_files[INSTALL_DETECT_FILES];

/* Returns the number of candidates.  Finding none is not an error. */
int install_detect_run(const InstallDetectOptions *opt, InstallDetectResult *out);

const char *install_status_name(InstallStatus s);
const char *install_stop_name(InstallStop s);

#endif /* LOVELOCK_INSTALL_DETECT_H */
