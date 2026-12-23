/* win_drop.h - the file of a WM_DROPFILES message. */
#ifndef LOVELOCK_WIN_DROP_H
#define LOVELOCK_WIN_DROP_H
#ifdef _WIN32

#include "host_path.h"
#include <windows.h>
#include <shellapi.h>

/* UTF-8 path of the first file.  Frees the drop.  Returns 0 if there is none. */
static inline int win_drop_take(HDROP drop, char *out, size_t n)
{
    static WCHAR wide[HOST_PATH_MAX];
    UINT len = DragQueryFileW(drop, 0, NULL, 0);
    int ok = len && len < HOST_PATH_MAX &&
             DragQueryFileW(drop, 0, wide, HOST_PATH_MAX) == len &&
             host_text_utf8(wide, out, n);
    DragFinish(drop);
    return ok;
}

#endif
#endif /* LOVELOCK_WIN_DROP_H */
