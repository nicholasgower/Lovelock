/*
 * host_present.h - how the finished game frame is placed and filtered in the
 * window (issue #42, docs/VIDEO.md section 6).
 *
 * The backends hand over the RGB frame from video_render_rgb().  This module
 * decides where it goes, maps the mouse through the same rectangle, and for
 * filters other than nearest makes the scaled image.  It never sees guest
 * memory, and knows nothing about SDL or Win32.
 */
#ifndef LOVELOCK_HOST_PRESENT_H
#define LOVELOCK_HOST_PRESENT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum HostFilter {
    HOST_FILTER_NEAREST = 0,
    HOST_FILTER_SHARP,          /* nearest, with blended edges at uneven scales */
    HOST_FILTER_CRT,            /* soft pixels, scanlines and a colour mask */
    HOST_FILTER_COUNT
} HostFilter;

typedef enum HostAspect {
    HOST_ASPECT_SQUARE = 0,     /* one game pixel is as tall as it is wide */
    HOST_ASPECT_4_3,            /* pixels shaped as on a 4:3 monitor */
    HOST_ASPECT_STRETCH,        /* fill the window */
    HOST_ASPECT_COUNT
} HostAspect;

typedef enum HostFit {
    HOST_FIT_AUTO = 0,          /* window: fill it; fullscreen: whole-number */
    HOST_FIT_INTEGER,           /* largest whole-number scale, black border */
    HOST_FIT_FULL,              /* largest size that keeps the aspect */
    HOST_FIT_COUNT
} HostFit;

/* All zero is the original presentation.  Only int-sized members: it is
 * compared as a whole. */
/* Change it through the settings, e.g. host_ui_step_setting(ui,
 * HOST_UI_SET_DISPLAY_FILTER, 1) for a hotkey, so that prefs, F9 and options
 * fixed on the command line stay right. */
typedef struct HostPresentConfig {
    HostFilter filter;
    HostAspect aspect;
    HostFit fit;
} HostPresentConfig;

typedef struct HostPresentView {
    int client_w, client_h;     /* window client area or screen, physical px */
    int frame_w, frame_h;       /* game frame, which grows with the window */
    int native_w, native_h;     /* the video mode's own size; gives 4:3 */
    int fullscreen;
} HostPresentView;

typedef struct HostPresentRect { int x, y, w, h; } HostPresentRect;

/* Where the game frame goes in the client area.  Drawing and mouse mapping
 * both use this.  Returns 0 (and an empty rectangle) for invalid sizes. */
int host_present_rect(const HostPresentConfig *cfg, const HostPresentView *v,
                      HostPresentRect *r);
/* Client px -> game px.  Points in the border give the nearest edge pixel. */
int host_present_map(const HostPresentConfig *cfg, const HostPresentView *v,
                     int x, int y, int *gx, int *gy);
/* The other way: the client px that map to a game px rectangle, for drawing
 * something over it.  At least 1x1, also where the picture is shrunk. */
int host_present_unmap(const HostPresentConfig *cfg, const HostPresentView *v,
                       const HostPresentRect *game, HostPresentRect *client);

/* Convert a height between square pixels and the chosen aspect.  The first
 * sizes the window; the second sizes the resizable canvas, so that a larger
 * window adds workspace in either aspect. */
int host_present_display_height(const HostPresentConfig *cfg,
                                int native_w, int native_h, int h);
int host_present_canvas_height(const HostPresentConfig *cfg,
                               int native_w, int native_h, int h);

/* Client size of a 4:3 window with automatic scale: scale x (2 on a monitor at
 * 100%), or on a smaller work
 * area the largest 4:3 size that fits it, but at least 1x.  A work area of 0
 * is unknown and gives scale x. */
void host_present_auto_4_3(int native_w, int native_h, int work_w, int work_h,
                           int scale, int *cw, int *ch);

/* Buffers and lookup tables of the software filters.  Zero-initialize. */
typedef struct HostPresent {
    HostPresentConfig cfg;      /* what the tables below were built for */
    int sw, sh, dw, dh;
    uint8_t *src;               /* last frame, to find changed rows */
    uint8_t *dirty;             /* per source row */
    uint32_t *px;               /* scaled image, dw x dh, 0xFFRRGGBB */
    uint32_t *line[2];          /* source rows already scaled to dw */
    int line_row[2];
    struct HostPresentTap *col, *row;
    uint16_t *scan;             /* brightness of each output row, 0..256 */
    int mask;
    uint8_t gain[256];
} HostPresent;

typedef struct HostPresentImage {
    const uint32_t *px;         /* rect.w x rect.h, draw at rect unscaled */
    HostPresentRect rect;
    int y0, y1;                 /* rows changed since the last call; may be empty */
} HostPresentImage;

/* Whether these settings leave the pixels alone, so that nothing is filtered.
 * A new setting that changes pixels must be tested here. */
int host_present_is_neutral(const HostPresentConfig *cfg);
/* Filter a frame (RGB24).  Returns 0 when the backend should scale the frame
 * itself with nearest sampling: for neutral settings, or without memory. */
int host_present_filter(HostPresent *hp, const HostPresentConfig *cfg,
                        const HostPresentView *v, const uint8_t *rgb,
                        HostPresentImage *out);
void host_present_free(HostPresent *hp);

/* Earliest time for the next frame after one that took from start to end, in
 * any unit.  Filtering shares the game's thread, so it gets at most half of the
 * time.  0 (no limit) without a filter. */
unsigned long long host_present_rest_until(const HostPresentConfig *cfg,
                                           unsigned long long start,
                                           unsigned long long end);

/* The whole client area in software, as RGB24, for runs without a window. */
void host_present_compose(HostPresent *hp, const HostPresentConfig *cfg,
                          const HostPresentView *v, const uint8_t *rgb,
                          uint8_t *out);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_PRESENT_H */
