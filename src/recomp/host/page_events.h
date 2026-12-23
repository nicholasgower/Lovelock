/*
 * page_events.h - event log overlay page (issue #55).
 *
 * Shows event_log.h with filters, one section per planet.  Everything here only
 * changes the list; the game never notices.  See docs/EVENT_LOG.md.
 *
 * To open it from elsewhere: host_pages_open(pages, HOST_PAGE_EVENTS).
 */
#ifndef LOVELOCK_HOST_PAGE_EVENTS_H
#define LOVELOCK_HOST_PAGE_EVENTS_H

#include "event_log.h"
#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_EVENTS "events"

/* Tab order. */
typedef enum EventsArea {
    EVENTS_LIST = 0,
    EVENTS_DETAIL,              /* only when its text needs scrolling */
    EVENTS_DISMISS,
    EVENTS_DISMISS_ALL,
    EVENTS_ORDER,
    EVENTS_CLOSE,
    EVENTS_AREAS
} EventsArea;

/* Register the page.  Returns 0, or -1 like host_pages_register(). */
int events_page_init(HostPages *pages);

/* Redraw if the log has changed while the page is open.  Cheap; call from the
 * UI poll. */
void events_page_poll(void);

/* For tests and scripted input; positions are client px.  The functions return
 * 0 if not visible. */
uint32_t events_page_selected(void);        /* serial, 0 if none */
int events_page_filter(void);               /* 0 all, else GuestNoticeKind + 1 */
int events_page_row_rect(uint32_t serial, HwRect *out);
int events_page_filter_rect(int filter, HwRect *out);
int events_page_button_rect(int area, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_PAGE_EVENTS_H */
