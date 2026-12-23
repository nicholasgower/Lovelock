/*
 * page_reference.h - overlay page with a searchable reference to Lovelock and
 * SimEarth (issue #23).  The topics are in reference_entries.c.
 */
#ifndef LOVELOCK_PAGE_REFERENCE_H
#define LOVELOCK_PAGE_REFERENCE_H

#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_REFERENCE "reference"

/* Returns 0, or -1 if the registry is full. */
int host_reference_page_register(HostPages *pages);

/* ---- for tests ----------------------------------------------------------- */

typedef struct HostReferenceView {
    int topic;                  /* index of the selected topic, -1 if none */
    int found;                  /* topics listed */
    int reading;                /* the keyboard scrolls the text */
    int offset, max_offset;     /* text scroll position, logical px */
    /* Client px; w == 0 when not shown. */
    HwRect search, list, text, button;
} HostReferenceView;

void host_reference_page_view(HostReferenceView *out);
/* Client px rect of a topic's row; 0 if it is not visible. */
int host_reference_page_row(int topic, HwRect *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_PAGE_REFERENCE_H */
