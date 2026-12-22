/*
 * page_dashboard.h - read-only planet dashboard overlay page (issue #52).
 *
 * Charts the game's own graph history (guest_history.h) and exports what is on
 * screen as CSV or PNG.  The page never reads the guest itself: the host passes
 * memory to dashboard_sample() between simulation steps, and drawing and
 * exports both use that one copy.  See docs/OVERLAY.md, "Planet dashboard".
 */
#ifndef LOVELOCK_HOST_PAGE_DASHBOARD_H
#define LOVELOCK_HOST_PAGE_DASHBOARD_H

#include "guest_history.h"
#include "guest_state.h"
#include "host_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_PAGE_DASHBOARD "dashboard"

typedef struct DashboardHost {
    void *user;
    const char *export_dir;     /* created when missing */
    const char *game_dir;       /* exports into this folder are refused */
    /* The page opened (1) or closed (0).  Sample only while it is open. */
    void (*active)(void *user, int on);
    void (*log)(void *user, const char *line);
} DashboardHost;

/* Tab order. */
typedef enum DashboardArea {
    DASHBOARD_LIST = 0,
    DASHBOARD_CSV,
    DASHBOARD_PNG,
    DASHBOARD_CLOSE,
    DASHBOARD_AREAS
} DashboardArea;

typedef struct Dashboard {
    DashboardHost host;
    HostPages *pages;
    int sampled;                /* history/state hold a copy since opening */
    GuestHistory history;
    GuestState state;
    uint8_t shown[GUEST_HISTORY_SERIES];
    int focus;                  /* highlighted series */
    int cursor;                 /* sample being read out, or -1 for newest */
    int area;                   /* DashboardArea with the keyboard */
    int hover_row, hover_button;
    HwList list;
    char status[360];
    int status_is_error;
} Dashboard;

/* Register the page.  Returns 0, or -1 like host_pages_register(). */
int dashboard_init(Dashboard *d, const DashboardHost *host, HostPages *pages);

/* Take a new copy.  Call only between simulation steps, with the page open.
 * Returns 1 and asks for a redraw if anything shown has changed. */
int dashboard_sample(Dashboard *d, const uint8_t *mem, size_t mem_size);

/* The plotted points of the visible series as CSV, oldest first.  malloc()ed
 * and NUL-terminated, or NULL when nothing is plotted. */
char *dashboard_csv(const Dashboard *d);
/* The chart as a top-down RGB24 image.  malloc()ed, or NULL as above. */
uint8_t *dashboard_image(const Dashboard *d, int *w, int *h);

/* Logical px positions, for tests and scripted input.  Return 0 if not
 * visible. */
int dashboard_row_rect(const Dashboard *d, HwView v, int series, HwRect *out);
int dashboard_button_rect(HwView v, int area, HwRect *out);
int dashboard_point(const Dashboard *d, HwView v, int series, int point,
                    int *x, int *y);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_PAGE_DASHBOARD_H */
