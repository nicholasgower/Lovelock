/* Timestamped export files that never replace an existing file. */
#ifndef LOVELOCK_HOST_EXPORT_FILE_H
#define LOVELOCK_HOST_EXPORT_FILE_H

#include <stddef.h>
#include <time.h>

/* Write data to DIR/PREFIX_YYYYMMDD_HHMMSS[_NN].EXT.  The file is created
 * exclusively, and removed again if it cannot be written completely.  Returns 0
 * with the path in out_path, or -1 with a message in err. */
int export_file_write(const char *dir, const char *prefix, const char *ext,
                      time_t when, const void *data, size_t len,
                      char *out_path, size_t out_path_sz,
                      char *err, size_t err_sz);

#endif