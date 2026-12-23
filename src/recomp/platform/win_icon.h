/*
 * win_icon.h - title bar, taskbar and Alt-Tab icons, for windows of both backends.
 */
#ifndef LOVELOCK_WIN_ICON_H
#define LOVELOCK_WIN_ICON_H
#ifdef _WIN32

#include <windows.h>
#include "../host/resource.h"

/* Use the program's own icon resource, which has a drawing for each size.
 * 0 if the program has none. */
static inline int win_set_icon(HWND win)
{
    HINSTANCE inst = GetModuleHandleA(NULL);
    HICON big = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(IDI_APPICON), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXICON),
                                  GetSystemMetrics(SM_CYICON), LR_SHARED);
    HICON small_icon = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(IDI_APPICON), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON),
                                         GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    if (big) SendMessageA(win, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small_icon) SendMessageA(win, WM_SETICON, ICON_SMALL, (LPARAM)small_icon);
    return big && small_icon;
}

#endif
#endif
