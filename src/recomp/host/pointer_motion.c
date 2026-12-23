/* pointer_motion.c - pointer speed and acceleration.  See pointer_motion.h. */
#include "pointer_motion.h"

#include "host_math.h"

/* One refusal can be the player's hand moving the mouse at the same moment. */
#define REFUSED_MAX 3

void pointer_motion_configure(PointerMotion *p, int speed, int accel)
{
    p->speed = speed < POINTER_SPEED_MIN ? POINTER_SPEED_MIN :
               speed > POINTER_SPEED_MAX ? POINTER_SPEED_MAX : speed;
    p->accel = accel != 0;
    pointer_motion_drop(p);
}

int pointer_motion_active(const PointerMotion *p)
{
    return !p->broken && (p->speed != 100 || p->accel);
}

void pointer_motion_drop(PointerMotion *p) { p->synced = 0; }

double pointer_motion_boost(double dist, unsigned long ms)
{
    /* Full from 3 units per ms, none up to 0.5. */
    double t = (dist / (ms < 1 ? 1 : ms > 100 ? 100 : ms) - 0.5) / 2.5;
    return 1.0 + (t < 0 ? 0 : t > 1 ? 1 : t);
}

static double clamp(double v, int n)
{
    return v < 0 ? 0 : v > n - 1 ? n - 1 : v;
}

int pointer_motion_move(PointerMotion *p, int x, int y, int w, int h,
                        unsigned long now_ms, int *out_x, int *out_y)
{
    *out_x = x;
    *out_y = y;
    if (!pointer_motion_active(p) || x < 0 || y < 0 || x >= w || y >= h) {
        p->synced = 0;
        return 0;
    }
    if (!p->synced) {
        p->synced = 1;
        p->x = p->at_x = x;
        p->y = p->at_y = y;
        p->ms = now_ms;
        return 0;
    }
    int dx = x - p->at_x, dy = y - p->at_y;
    if (dx || dy) {
        double gain = p->speed / 100.0;
        if (p->accel)
            gain *= pointer_motion_boost(host_sqrt((double)dx * dx + (double)dy * dy),
                                              now_ms - p->ms);
        p->x = clamp(p->x + dx * gain, w);
        p->y = clamp(p->y + dy * gain, h);
        p->ms = now_ms;
    }
    *out_x = p->at_x = (int)(p->x + 0.5);
    *out_y = p->at_y = (int)(p->y + 0.5);
    return *out_x != x || *out_y != y;
}

int pointer_motion_was_set(PointerMotion *p, int from_x, int from_y, int x, int y)
{
    if (x != from_x || y != from_y) {
        p->refused = 0;
        return 0;
    }
    p->synced = 0;
    if (++p->refused < REFUSED_MAX) return 0;
    p->broken = 1;
    return 1;
}
