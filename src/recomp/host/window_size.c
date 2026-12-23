/* How large the game window is; see window_size.h. */
#include "window_size.h"
#include "host_dpi.h"

int window_size_auto_4_3(const WindowSizing *s)
{
    return s->present.aspect == HOST_ASPECT_4_3 && s->mode == HOST_SCALE_AUTO;
}

static int fit_scale(int w, int h, int aw, int ah)
{
    if (aw <= 0 || ah <= 0) return 2;
    int k = aw / w < ah / h ? aw / w : ah / h;
    if (k < 1) k = 1;
    return k > 16 ? 16 : k;
}

int window_size_scale(const WindowSizing *s, int w, int h)
{
    if (w <= 0) w = 640;
    if (h <= 0) h = 350;
    /* At 100% title bar and borders do not count, as before Lovelock knew about
     * scaling.  Above, they are larger and the picture often fills the monitor. */
    int aw = s->dpi > HOST_DPI_100 ? s->room_w : s->work_w;
    int ah = s->dpi > HOST_DPI_100 ? s->room_h : s->work_h;
    switch (s->mode) {
        case HOST_SCALE_1: return host_dpi_scale(1, s->dpi);
        case HOST_SCALE_2: return host_dpi_scale(2, s->dpi);
        case HOST_SCALE_3: return host_dpi_scale(3, s->dpi);
        case HOST_SCALE_FIT: return fit_scale(w, h, aw, ah);
        case HOST_SCALE_AUTO:
        default:
            return host_dpi_auto_scale(w, h, s->limit ? aw : 0, s->limit ? ah : 0,
                                       s->dpi);
    }
}

void window_size_default(const WindowSizing *s, int *cw, int *ch)
{
    int w = s->native_w > 0 ? s->native_w : 640;
    int h = s->native_h > 0 ? s->native_h : 350;
    if (window_size_auto_4_3(s)) {
        host_present_auto_4_3(w, h, s->room_w, s->room_h, host_dpi_scale(2, s->dpi),
                              cw, ch);
    } else {
        h = host_present_display_height(&s->present, w, h, h);
        int scale = window_size_scale(s, w, h);
        *cw = w * scale;
        *ch = h * scale;
    }
    *cw = host_dpi_from_px(*cw, s->dpi, s->points);
    *ch = host_dpi_from_px(*ch, s->dpi, s->points);
}

void window_size_rescaled(const WindowSizing *now, const WindowSizing *next,
                          int last_w, int last_h, int last_dpi, int *cw, int *ch)
{
    int base = next->mode == HOST_SCALE_1 ? 1 : 2, w = last_w, h = last_h;
    window_size_default(now, cw, ch);
    host_dpi_resize(&w, &h, base, last_dpi, now->dpi, now->points);
    if (last_w <= 0 || last_h <= 0 || (w == *cw && h == *ch)) {
        window_size_default(next, cw, ch);
        return;
    }
    *cw = last_w;
    *ch = last_h;
    host_dpi_resize(cw, ch, base, last_dpi, next->dpi, next->points);
    if (next->limit && next->room_w > 0 && next->room_h > 0) {
        if (*cw > next->room_w) *cw = next->room_w;
        if (*ch > next->room_h) *ch = next->room_h;
    }
}
