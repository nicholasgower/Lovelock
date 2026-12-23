/* host_dirs.h - create folders, also below drive roots and network shares. */
#ifndef LOVELOCK_HOST_DIRS_H
#define LOVELOCK_HOST_DIRS_H

#include <stddef.h>

int host_is_dir(const char *path);

/* Create path and its parents.  Returns 0 if it is a folder afterwards, else -1. */
int host_mkdir_p(const char *path);

/* Length of the start of path that can only exist, never be created: "/", and on
 * Windows also "C:\" and "\\server\share\". */
size_t host_dir_root_len(const char *path);

#endif /* LOVELOCK_HOST_DIRS_H */
