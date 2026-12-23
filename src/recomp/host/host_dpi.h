/*
 * host_dpi.h - all conversions between monitor scaling and pixels (issue #73).
 *
 * Three units meet in the window code:
 *   px      physical pixels: what is drawn, and what pages and filters see
 *   desktop the units of window positions and sizes.  The same as px on Windows
 *           and X11; on macOS and Wayland ("points") one can be several px
 *   dpi     scaling of the monitor, 96 = 100%.  In points, px = desktop*dpi/96
 *
 * One game pixel is drawn as a whole number of px, so a scaling between two
 * whole numbers does not make the picture uneven.  Everything here is pure; at
 * 96 dpi all of it returns what Lovelock did before it knew about scaling.
 */
#ifndef LOVELOCK_HOST_DPI_H
#define LOVELOCK_HOST_DPI_H

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_DPI_100 96

/* A usable value: 0 or nonsense counts as 100%, and 500% is the most. */
int host_dpi_clean(int dpi);

/* px per game pixel for a scale setting made for a 100% monitor: scale 2 is 2
 * at 100 and 125%, 3 at 150 and 175%, 4 at 200%.  At least 1. */
int host_dpi_scale(int scale, int dpi);

/* The same for automatic scale (2), but smaller if a w x h picture would not
 * fit the work area.  All in px; a work area of 0 is unknown. */
int host_dpi_auto_scale(int w, int h, int work_w, int work_h, int dpi);

/* A window size (desktop units) for a monitor with another scaling.  The game's
 * canvas stays the same, because the size follows host_dpi_scale(scale), and
 * going back gives the old size.  scale is 1 for a 1x window, else 2.
 * An unknown dpi (0) changes nothing. */
void host_dpi_resize(int *w, int *h, int scale, int old_dpi, int new_dpi,
                     int points);

/* desktop size <-> px size on one monitor */
int host_dpi_to_px(int v, int dpi, int points);
int host_dpi_from_px(int v, int dpi, int points);

/* The scaling a window has, given its size in both units and the scaling the
 * system reports for its monitor. */
int host_dpi_of(int desktop_w, int px_w, int monitor_dpi);

/* A pointer position in a window (desktop units) to px. */
typedef struct HostDpiMap { int win_w, win_h, px_w, px_h; } HostDpiMap;
void host_dpi_point(const HostDpiMap *m, int x, int y, int *px, int *py);

/* Give a window at *x, *y (w x h) the size nw x nh around the same center, then
 * move it into the work area: the top left corner wins if it does not fit.
 * Keeping the center on its monitor stops two monitors from passing the window
 * back and forth. */
void host_dpi_recenter(int *x, int *y, int w, int h, int nw, int nh,
                       int work_x, int work_y, int work_w, int work_h);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_DPI_H */
