/*
 * page_recents.h - overlay page with the recent planets (issue #37).
 *
 * Shows recents.h, opens an entry through open_request.h, and has the switch for
 * file_assoc.h.  Removing entries never touches the planets.
 *
 * To open it from elsewhere: host_pages_open(pages, HOST_PAGE_RECENTS).
 */
#ifndef LOVELOCK_PAGE_RECENTS_H
#define LOVELOCK_PAGE_RECENTS_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_RECENTS "recents"

/* Tab order. */
typedef enum RecentsArea {
    RECENTS_LIST = 0,
    RECENTS_OPEN,
    RECENTS_FOLDER,
    RECENTS_REMOVE,
    RECENTS_CLEAR,
    RECENTS_CLOSE,
    RECENTS_ASSOC,              /* only where file_assoc.h is available */
    RECENTS_AREAS
} RecentsArea;

/* Show a file in the desktop's file manager.  Returns 0, or -1 with a message. */
typedef int (*RecentsReveal)(const char *path, char *err, size_t errsz);

/* Register the page.  Returns 0, or -1 like host_pages_register(). */
int recents_page_init(HostPages *pages, RecentsReveal reveal);
/* From the UI poll: looks at one file at a time while the page is open. */
void recents_page_poll(void);

/* For tests; positions are client px.  They return 0 if not visible. */
int recents_page_selected(void);
const char *recents_page_message(void);
int recents_page_row_rect(int row, HwRect *out);
int recents_page_button_rect(int area, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_RECENTS_H */
