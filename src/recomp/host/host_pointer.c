/* host_pointer.c - see host_pointer.h. */
#include "host_pointer.h"

/* Without the math library, which not every build links.  v is 0..2. */
static double root(double v)
{
    double r = 1;
    if (v <= 0) return 0;
    for (int i = 0; i < 24; i++) r = 0.5 * (r + v / r);
    return r;
}

static double limit(double v, int size)
{
    double most = size > 0 ? size - 1 : 0;
    return v < 0 ? 0 : v > most ? most : v;
}

int host_pointer_move(HostPointer *p, int *x, int *y, double dx, double dy,
                      int w, int h)
{
    int ox = *x, oy = *y;
    /* Something else moved it: go on from there. */
    if ((int)p->x != ox) p->x = ox + 0.5;
    if ((int)p->y != oy) p->y = oy + 0.5;
    p->x = limit(p->x + dx, w);
    p->y = limit(p->y + dy, h);
    *x = (int)p->x;
    *y = (int)p->y;
    return *x != ox || *y != oy;
}

double host_stick_vector(int x, int y, int deadzone, double *vx, double *vy)
{
    double fx = x / 32767.0, fy = y / 32767.0, dead = deadzone / 100.0;
    double len = root(fx * fx + fy * fy);
    *vx = *vy = 0;
    if (len <= dead || len <= 0 || dead >= 1) return 0;
    double strength = ((len > 1 ? 1 : len) - dead) / (1 - dead);
    *vx = fx / len * strength;
    *vy = fy / len * strength;
    return strength;
}
