/*
 * page_shortcuts.h - overlay page that changes the host shortcuts (issue #47).
 * It is opened from the Input tab and shows whatever host_actions.h has
 * registered, so a new action needs no change here.
 */
#ifndef LOVELOCK_PAGE_SHORTCUTS_H
#define LOVELOCK_PAGE_SHORTCUTS_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_SHORTCUTS "shortcuts"

/* notice is shown when the page is first opened, e.g. a problem with the
 * shortcuts file; it may be NULL.  Returns 0, or -1 if the registry is full. */
int host_shortcuts_page_register(HostPages *pages, const char *notice);

/* Client px rects of the drawn controls, for tests.  Row 0 is the profile, row
 * n + 1 action n; slot is ignored for row 0.  Return 0 if not visible. */
int host_shortcuts_page_slot(int row, int slot, HwRect *out);
int host_shortcuts_page_button(int button, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_SHORTCUTS_H */
