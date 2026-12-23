/* page_assist.h - the Assists page of the F9 menu (issue #57). */
#ifndef LOVELOCK_PAGE_ASSIST_H
#define LOVELOCK_PAGE_ASSIST_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_ASSIST "assist"

/* log may be NULL.  Returns 0, or -1 if the registry is full. */
int assist_page_init(HostPages *pages, void (*log)(void *user, const char *line));
/* From the UI poll: tell the player when another planet ended the assists. */
void assist_page_poll(unsigned long now_ms);

/* For tests: client px rect of a row; 0 if it is not visible.  The assists come
 * first, by AssistId, then "Turn all off" and "Back". */
int assist_page_row(int row, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_ASSIST_H */
