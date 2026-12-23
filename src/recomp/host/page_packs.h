/*
 * page_packs.h - the Extension packs page of the F9 menu (issue #77): what each pack
 * holds, on or off, and buttons that take over its shortcuts or picture settings.
 */
#ifndef LOVELOCK_PAGE_PACKS_H
#define LOVELOCK_PAGE_PACKS_H

#include "../host_ui.h"
#include "extension_packs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_PACKS "packs"

/* In Tab order. */
enum {
    PACKS_LIST = 0,
    PACKS_DETAIL,               /* only if its text needs scrolling */
    PACKS_SWITCH,
    PACKS_SHORTCUTS,
    PACKS_PICTURE,
    PACKS_CLOSE,
    PACKS_AREAS
};

/* After host_ui_init() and packs_init().  Returns 0, or -1 if the registry is full. */
int packs_page_register(HostUi *ui);

/* ---- for tests ---------------------------------------------------------- */

int packs_page_selected(void);
int packs_page_area(void);
const char *packs_page_message(void);
const char *packs_page_detail(void);
/* Client px; 0 if not shown. */
int packs_page_row_rect(int row, HwRect *out);
int packs_page_button_rect(int area, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_PACKS_H */
