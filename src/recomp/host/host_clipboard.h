/*
 * host_clipboard.h - text clipboard for host overlays (issue #51).
 *
 * Text fields talk to a provider, never to the desktop.  main.c selects the
 * platform provider for a real window; headless and scripted runs select the
 * in-memory one or none, so tests cannot read or change the user's clipboard.
 */
#ifndef LOVELOCK_HOST_CLIPBOARD_H
#define LOVELOCK_HOST_CLIPBOARD_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum HostClipResult {
    HOST_CLIP_OK = 0,
    HOST_CLIP_EMPTY,            /* nothing there, or no text format */
    HOST_CLIP_FAILED            /* busy, refused, out of memory */
} HostClipResult;

typedef struct HostClipboard {
    /* On OK, *text is a malloc'd copy of len bytes plus a terminator, which the
     * caller frees.  It is untrusted: it may hold NULs, newlines and malformed
     * UTF-8.  Otherwise *text is NULL. */
    HostClipResult (*get_text)(void *user, char **text, size_t *len);
    /* text is valid UTF-8 without NULs, but is not terminated. */
    HostClipResult (*set_text)(void *user, const char *text, size_t len);
    void *user;
} HostClipboard;

/* The provider every host text field uses.  NULL (the default) = none. */
const HostClipboard *host_clipboard(void);
void host_clipboard_use(const HostClipboard *c);

/* The desktop clipboard: SDL2's in SDL2 builds, otherwise Win32's.  window is
 * the owner HWND (unused by SDL2).  NULL when this build has none. */
const HostClipboard *host_clipboard_platform(void *window);

/* In-memory provider for tests and scripted runs. */
typedef struct HostClipboardMemory {
    char *text;                 /* NULL = empty */
    size_t len;
    int fail;                   /* refuse both operations */
    int gets, sets;             /* calls, including refused ones */
} HostClipboardMemory;

HostClipboard host_clipboard_memory(HostClipboardMemory *m);
/* Replace the contents; text NULL empties it. */
HostClipResult host_clipboard_memory_set(HostClipboardMemory *m,
                                         const char *text, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_CLIPBOARD_H */
