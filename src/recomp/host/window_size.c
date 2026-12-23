/* How large the game window is; see window_size.h. */
#include "window_size.h"
#include "host_dpi.h"

#include <stddef.h>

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

const WindowMonitor *window_dpi_monitor(const WindowMonitor *m, int count,
                                        const WindowMonitor *current, int dpi,
                                        int px, int py)
{
    const WindowMonitor *any = NULL;
    if (current && current->dpi == dpi) return current;
    for (int i = 0; i < count; i++) {
        const WinRect *b = &m[i].bounds;
        if (m[i].dpi != dpi) continue;
        if (px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h)
            return &m[i];
        if (!any) any = &m[i];
    }
    return any ? any : current;
}

void window_dpi_changed(const WindowDpiChange *c, WindowDpiAsked *asked,
                        WindowDpiResult *out)
{
    WindowDpiAsked a = *asked;
    WindowDpiResult r = { 1, c->suggested, 0, 0 };
    asked->dpi = 0;
    if (c->minimized) {
        r.move = 0;
    } else if (c->fullscreen) {         /* cover the monitor it is on now */
        if (c->monitor) r.rect = c->monitor->bounds;
        else r.move = 0;
    } else if (c->maximized) {
        /* Windows knows best, and the normal size is not in use. */
    } else if (a.dpi == c->dpi && a.w == c->suggested.w && a.h == c->suggested.h) {
        /* Exactly where the mouse holds it: any other place could put the window
         * back on the monitor it came from. */
        r.save_w = a.client_w;
        r.save_h = a.client_h;
    } else {
        WinRect work = { 0, 0, 0, 0 };
        if (c->monitor) work = c->monitor->work;
        r.save_w = c->client_w;
        r.save_h = c->client_h;
        r.rect.w = c->client_w + c->frame_w;
        r.rect.h = c->client_h + c->frame_h;
        host_dpi_recenter(&r.rect.x, &r.rect.y, c->suggested.w, c->suggested.h,
                          r.rect.w, r.rect.h, work.x, work.y, work.w, work.h);
    }
    *out = r;
}
