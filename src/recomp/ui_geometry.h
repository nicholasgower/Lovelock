/*
 * ui_geometry.h - pure host-window <-> guest-pixel geometry helpers.
 *
 * Shared by the Win32/SDL2 window backends in main.c and exercised directly
 * by tools/runtime_selftest.c (no SDL/Win32 headers needed).
 */
#ifndef SIMEARTH_UI_GEOMETRY_H
#define SIMEARTH_UI_GEOMETRY_H

/* Native client size for a video mode: 2x integer scale when it fits inside
 * the desktop work area (work_w/work_h <= 0 means unknown, keep 2x), else
 * 1x.  Negative/zero mode sizes fall back to the 640x350 default. */
static inline void ui_target_client_size_for(int vw, int vh,
                                             int work_w, int work_h,
                                             int *cw, int *ch)
{
    if (vw <= 0) vw = 640;
    if (vh <= 0) vh = 350;
    int scale = 2;
    if (work_w > 0 && work_h > 0 &&
        (vw * scale > work_w || vh * scale > work_h))
        scale = 1;
    if (cw) *cw = vw * scale;
    if (ch) *ch = vh * scale;
}

/* Window-client coordinates -> guest pixel coordinates.  The game's UI and
 * INT 33 coordinates are expressed in the 640x350 EGA mode-10h space across
 * the supported display modes, so callers pass 640/350 as gw/gh.  Returns 0
 * for a degenerate window and leaves outputs untouched. */
static inline int ui_map_client_point(int mx, int my, int cw, int ch,
                                      int gw, int gh, int *gx, int *gy)
{
    if (cw <= 0 || ch <= 0 || gw <= 0 || gh <= 0) return 0;
    if (gx) *gx = mx * gw / cw;
    if (gy) *gy = my * gh / ch;
    return 1;
}

#endif
