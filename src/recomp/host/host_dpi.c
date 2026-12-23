/* Monitor scaling; see host_dpi.h. */
#include "host_dpi.h"

int host_dpi_clean(int dpi)
{
    if (dpi < 48) return HOST_DPI_100;
    return dpi > 480 ? 480 : dpi;
}

/* v * num / den, rounded to the nearest */
static int ratio(int v, long long num, long long den)
{
    long long n = v * num;
    return (int)((n < 0 ? n - den / 2 : n + den / 2) / den);
}

int host_dpi_scale(int scale, int dpi)
{
    if (scale < 1) scale = 1;
    /* Halves round down: 125% keeps 2x. */
    int s = (2 * scale * host_dpi_clean(dpi) + HOST_DPI_100 - 1) /
            (2 * HOST_DPI_100);
    return s < 1 ? 1 : s;
}

int host_dpi_auto_scale(int w, int h, int work_w, int work_h, int dpi)
{
    int s = host_dpi_scale(2, dpi);
    if (work_w > 0 && work_h > 0)
        while (s > 1 && (w * s > work_w || h * s > work_h)) s--;
    return s;
}

int host_dpi_to_px(int v, int dpi, int points)
{
    return points ? ratio(v, host_dpi_clean(dpi), HOST_DPI_100) : v;
}

int host_dpi_from_px(int v, int dpi, int points)
{
    return points ? ratio(v, HOST_DPI_100, host_dpi_clean(dpi)) : v;
}

void host_dpi_resize(int *w, int *h, int scale, int old_dpi, int new_dpi,
                     int points)
{
    if (old_dpi <= 0 || new_dpi <= 0 || old_dpi == new_dpi) return;
    long long num = host_dpi_scale(scale, new_dpi);
    long long den = host_dpi_scale(scale, old_dpi);
    if (points) {
        num *= host_dpi_clean(old_dpi);
        den *= host_dpi_clean(new_dpi);
    }
    *w = ratio(*w, num, den);
    *h = ratio(*h, num, den);
}

int host_dpi_of(int desktop_w, int px_w, int monitor_dpi)
{
    int dpi = host_dpi_clean(monitor_dpi);
    if (desktop_w <= 0 || px_w <= 0 || desktop_w == px_w) return dpi;
    return host_dpi_clean(ratio(dpi, px_w, desktop_w));
}

void host_dpi_point(const HostDpiMap *m, int x, int y, int *px, int *py)
{
    int scaled = m->win_w > 0 && m->win_h > 0 && m->px_w > 0 && m->px_h > 0;
    *px = scaled ? (int)((long long)x * m->px_w / m->win_w) : x;
    *py = scaled ? (int)((long long)y * m->px_h / m->win_h) : y;
}

static int inside(int v, int size, int from, int room)
{
    if (v + size > from + room) v = from + room - size;
    return v < from ? from : v;
}

void host_dpi_recenter(int *x, int *y, int w, int h, int nw, int nh,
                       int work_x, int work_y, int work_w, int work_h)
{
    *x += (w - nw) / 2;
    *y += (h - nh) / 2;
    if (work_w <= 0 || work_h <= 0) return;
    *x = inside(*x, nw, work_x, work_w);
    *y = inside(*y, nh, work_y, work_h);
}
