/*
 * save_import.h - copy .pla saves from another folder (issue #21).
 *
 * Only regular files that pass pla_file_check() are copied, never from
 * subfolders of a folder.  A file that already exists is never replaced, and the source is
 * only read.  A copy appears under its name only when it is complete.  UTF-8.
 */
#ifndef LOVELOCK_SAVE_IMPORT_H
#define LOVELOCK_SAVE_IMPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Write a file that must not exist yet, with this date.  It appears under its name
 * only when it is complete.  Returns 1, or 0 with nothing left behind and errno
 * EEXIST if the name is taken. */
int save_write_new(const char *path, const uint8_t *data, size_t size, int64_t when);

/* Set the date of a file: it tells saves apart. */
void save_set_time(const char *path, int64_t when);

typedef struct SaveImport {
    int good;           /* copied, or would be */
    int exists;         /* skipped: the name is taken */
    int damaged;        /* skipped: not a complete save */
    int failed;         /* could not be read or written */
    char example[200];   /* the first file that was skipped or failed */
    char failed_names[80];      /* comma separated, with "..." if there are more */
} SaveImport;

/* from is a folder or one save.  to need not exist unless copy is set.  copy = 0 only counts.  Returns 0, or -1
 * if from cannot be listed. */
int save_import(const char *from, const char *to, int copy, SaveImport *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SAVE_IMPORT_H */
