/* save_restore.c - see save_restore.h. */
#include "save_restore.h"

#include "host_error.h"
#include "host_path.h"
#include "host_text.h"
#include "pla_file.h"
#include "save_backup.h"
#include "save_paths.h"
#include "save_sync.h"
#include "save_txn.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

/* For keep_old(), which gets only the path. */
static const char *g_game_dir;
static char g_no_backup[HOST_PATH_MAX + 300];

static int keep_old(const char *dest)
{
    return save_backup_make_for(SAVE_BACKUP_RESTORED, dest, g_game_dir, NULL,
                                g_no_backup, sizeof g_no_backup);
}

static int fail(char *err, size_t n, const char *why)
{
    snprintf(err, n, host_text("saves.restore_failed", "Not restored: %s"), why);
    return 0;
}

int save_restore(const char *from, const char *to, const char *game_dir,
                 char *err, size_t n)
{
    char full[HOST_PATH_MAX], why[HOST_PATH_MAX + 300];
    size_t size = 0;
    if (!SAVE_TXN_SUPPORTED)
        return fail(err, n, host_text("saves.no_restore", "this system cannot replace "
                                      "files safely.  Restore it as a new file."));
    /* A full path: save_path_check() lets relative ones pass in some cases. */
    if (!host_path_abs(to, full, sizeof full))
        return fail(err, n, host_text("save.path_unusable",
                                      "This file name cannot be used."));
    if (!save_path_check(full, game_dir, why, sizeof why)) return fail(err, n, why);

    errno = 0;
    uint8_t *data = pla_file_read(from, &size);
    if (!data) {
        save_read_problem(from, errno, why, sizeof why);
        return fail(err, n, why);
    }
    unsigned bad = pla_load_check(data, size > PLA_FILE_SIZE ? PLA_FILE_SIZE : size, NULL);
    if (bad) {
        free(data);
        return fail(err, n, pla_load_error_text(bad));
    }
    g_game_dir = game_dir;
    g_no_backup[0] = '\0';
    host_error_mute(1);                 /* the page tells the player */
    errno = 0;
    SaveTxn *t = save_txn_begin(full, game_dir, 1, keep_old);
    int ok = t && save_txn_write(t, data, PLA_FILE_SIZE) == (long)PLA_FILE_SIZE;
    int e = errno;
    if (t) ok = save_txn_end(t) == SAVE_TXN_PUBLISHED && ok;
    host_error_mute(0);
    free(data);
    if (ok) return 1;
    if (g_no_backup[0]) {
        snprintf(why, sizeof why, host_text("saves.restore_no_backup",
                 "the file there now could not be backed up (%s)."), g_no_backup);
        return fail(err, n, why);
    }
    save_write_problem(full, e, why, sizeof why);
    return fail(err, n, why);
}
