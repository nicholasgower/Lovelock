/*
 * ui_geometry.h - pure host-window <-> guest-pixel geometry helpers.
 *
 * Shared by the Win32/SDL2 window backends in main.c and exercised directly
 * by tools/runtime_selftest.c (no SDL/Win32 headers needed).
 */
#ifndef SIMEARTH_UI_GEOMETRY_H
#define SIMEARTH_UI_GEOMETRY_H

/* Guest virtual UI canvas limits for the EGA planar framebuffer: 4 planes of
 * 64 KiB (stride * height) and the DGROUP line-offset table capacity
 * (0x7FF4..0x8507 = 650 entries).  Width must be a multiple of 8 pixels. */
#define UI_VIRTUAL_MAX_W 2040
#define UI_VIRTUAL_MAX_H 650
#define UI_VIRTUAL_MAX_PLANE_BYTES 65536
#define UI_VIRTUAL_MAX_STRIDE 255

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

/* Choose the guest virtual UI resolution and physical pixels-per-virtual-pixel
 * scale for a host client size.  The baseline UI scale is the window's normal
 * 2x DOS-style presentation (or 1x when explicitly selected), so the initial
 * window keeps the original 640x350 (or active mode's native) UI layout.  A
 * larger window then expands the virtual canvas (more gray desktop workspace,
 * stretched cyan header, same header-button size) rather than zooming the UI.
 * If the requested canvas exceeds the EGA plane/line-table limits, the integer
 * physical scale is increased until it fits.  Window sizes smaller than the
 * native canvas fall back to the native virtual resolution (the host presents
 * it into the smaller client rectangle) so the UI never shrinks below DOS.
 * The normal 2x is max_scale: more on a monitor with a higher scaling (see
 * host_dpi.h).
 * Returns 1 when the returned virtual size was derived from the client size,
 * 0 for the native fallback. */
static inline int ui_virtual_res_for_client_max(int cw, int ch, int base_scale,
                                                int max_scale,
                                                int native_w, int native_h,
                                                int *vw_out, int *vh_out,
                                                int *scale_out)
{
    if (native_w <= 0) native_w = 640;
    if (native_h <= 0) native_h = 350;
    if (base_scale < 1) base_scale = 1;
    int start = base_scale > max_scale ? max_scale : base_scale;
    if (cw <= 0 || ch <= 0) {
        if (vw_out) *vw_out = native_w;
        if (vh_out) *vh_out = native_h;
        if (scale_out) *scale_out = start;
        return 0;
    }
    for (int s = start; s <= 16; s++) {
        int vw = cw / s;
        int vh = ch / s;
        if (vw < native_w || vh < native_h) break;
        vw = (vw / 8) * 8;
        if (vw < native_w) vw = native_w;
        int stride = vw / 8;
        if (stride > UI_VIRTUAL_MAX_STRIDE ||
            vw > UI_VIRTUAL_MAX_W ||
            vh > UI_VIRTUAL_MAX_H) continue;
        if ((long)stride * vh > UI_VIRTUAL_MAX_PLANE_BYTES) continue;
        if ((long)stride * (vh - 1) >= UI_VIRTUAL_MAX_PLANE_BYTES) continue;
        if (vw_out) *vw_out = vw;
        if (vh_out) *vh_out = vh;
        if (scale_out) *scale_out = s;
        return 1;
    }
    if (vw_out) *vw_out = native_w;
    if (vh_out) *vh_out = native_h;
    if (scale_out) *scale_out = start;
    return 0;
}

static inline int ui_virtual_res_for_client(int cw, int ch, int base_scale,
                                            int native_w, int native_h,
                                            int *vw_out, int *vh_out,
                                            int *scale_out)
{
    return ui_virtual_res_for_client_max(cw, ch, base_scale, 2, native_w, native_h,
                                         vw_out, vh_out, scale_out);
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
