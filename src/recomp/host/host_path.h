/*
 * host_path.h - host files by UTF-8 path.
 *
 * Inside Lovelock a host path is UTF-8.  On Windows these functions convert it
 * at the last moment and call the wide API, so names outside the system code
 * page work, and so do full paths over 260 characters.  Text that is not valid
 * UTF-8 is taken as the system code page: that is what argv, the settings and
 * the guest still supply.  Elsewhere a path is just bytes.
 *
 * Functions returning int give 1 on success and 0 with errno set, unless noted.
 */
#ifndef LOVELOCK_HOST_PATH_H
#define LOVELOCK_HOST_PATH_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* The one limit for a path, with its NUL.  Longer paths are refused, not cut. */
#define HOST_PATH_MAX 4096

typedef enum {
    HOST_PATH_ERROR = -1,   /* could not tell, for example on a lost network drive */
    HOST_PATH_ABSENT,
    HOST_PATH_FILE,
    HOST_PATH_DIR,
    HOST_PATH_OTHER
} HostPathKind;

typedef struct HostStat {
    HostPathKind kind;      /* of the target, for a POSIX link */
    int      is_link;       /* symbolic link, junction or other reparse point */
    int      online_only;   /* a cloud file that reading would download */
    uint64_t size;
    int64_t  mtime;         /* seconds since 1970, UTC */
} HostStat;

/* ---- names: no disk access ---------------------------------------------- */

/* The part after the last separator.  '\' separates only on Windows. */
const char *host_path_base(const char *path);

/* The folder holding path: "." for a plain name, and a root is its own parent.
 * Trailing separators are ignored. */
int host_path_dir(const char *path, char *out, size_t n);

/* An absolute path without "." and "..".  Does not resolve links. */
int host_path_abs(const char *path, char *out, size_t n);

/* Starts at a root or, on Windows, names a drive. */
int host_path_is_rooted(const char *path);

/* Text known to be in the system code page (argv, the ANSI API) to UTF-8. */
int host_path_from_native(const char *native, char *out, size_t n);

/* UTF-8 to the system code page, for the settings file and the C library.  0 with
 * errno EILSEQ if it cannot hold the name. */
int host_path_to_native(const char *path, char *out, size_t n);

/* An environment variable holding a path.  0 if unset, empty or too long. */
int host_path_getenv(const char *name, char *out, size_t n);

/* ---- files -------------------------------------------------------------- */

/* errno is EBUSY if another program has the file open and does not share it. */
FILE *host_fopen(const char *path, const char *mode);

/* The same, but waits up to half a second for the other program. */
FILE *host_fopen_wait(const char *path, const char *mode);

/* Create a file that must not exist yet, for reading and writing (binary). */
FILE *host_fopen_new(const char *path);

/* Flush to the disk. */
int host_fsync(FILE *f);

int host_stat(const char *path, HostStat *st);
HostPathKind host_path_kind(const char *path);

/* Follow every link in the path of an existing file. */
int host_path_resolve(const char *path, char *out, size_t n);

/* DOS names ignore case.  If there is no file PATH, but its folder has one whose
 * name differs only in the case of A-Z, change PATH to that name.  Does nothing on
 * Windows, which ignores case itself. */
void host_path_match_case(char *path);

int host_remove(const char *path);
int host_mkdir(const char *path);

/* Rename a file on one volume, atomically and durably.  Waits up to half a
 * second for a scanner or sync client to let go.  host_replace() replaces the
 * destination; host_rename_new() fails with EEXIST instead. */
int host_replace(const char *from, const char *to);
int host_rename_new(const char *from, const char *to);

/* Call fn for every name in a folder except "." and "..", in no fixed order.
 * A nonzero return stops.  fn may remove the file it was given. */
int host_list_dir(const char *dir, int (*fn)(void *user, const char *name),
                  void *user);

#ifdef _WIN32
#include <wchar.h>
/* For other Win32 calls.  host_path_wide() adds the long path prefix when it is
 * needed; the other two only convert. */
int host_path_wide(const char *path, wchar_t *out, size_t n);
int host_text_wide(const char *text, wchar_t *out, size_t n);
int host_text_utf8(const wchar_t *text, char *out, size_t n);
#endif

#endif /* LOVELOCK_HOST_PATH_H */
