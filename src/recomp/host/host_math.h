/* host_math.h - what host code needs of <math.h>, without linking libm. */
#ifndef LOVELOCK_HOST_MATH_H
#define LOVELOCK_HOST_MATH_H

static inline double host_sqrt(double v)
{
    if (v <= 0) return 0;
    double r = v > 1 ? v : 1, next;
    while ((next = (r + v / r) / 2) < r) r = next;      /* from above */
    return r;
}

#endif /* LOVELOCK_HOST_MATH_H */
