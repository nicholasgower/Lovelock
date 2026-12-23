/*
 * win_icon.h - title bar, taskbar and Alt-Tab icons, for windows of both backends.
 */
#ifndef LOVELOCK_WIN_ICON_H
#define LOVELOCK_WIN_ICON_H
#ifdef _WIN32

#include <windows.h>
#include "../host/resource.h"

/* The drawing for this size.  Without LR_SHARED, which would return the first size
 * loaded for every later request. */
static inline HICON win_load_icon(HINSTANCE inst, int size_x, int size_y)
{
    return (HICON)LoadImageA(inst, MAKEINTRESOURCEA(IDI_APPICON), IMAGE_ICON,
                             GetSystemMetrics(size_x), GetSystemMetrics(size_y), 0);
}

/* Use the program's own icon resource, which has a drawing for each size.
 * 0 if the program has none. */
static inline int win_set_icon(HWND win)
{
    static HICON big, small_icon;       /* kept until the program ends */
    HINSTANCE inst = GetModuleHandleA(NULL);
    if (!big) big = win_load_icon(inst, SM_CXICON, SM_CYICON);
    if (!small_icon) small_icon = win_load_icon(inst, SM_CXSMICON, SM_CYSMICON);
    if (big) SendMessageA(win, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small_icon) SendMessageA(win, WM_SETICON, ICON_SMALL, (LPARAM)small_icon);
    return big && small_icon;
}

#endif
#endif
