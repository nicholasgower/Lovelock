/* contrast.h - WCAG contrast ratio of two opaque colors, 1 to 21. */
#ifndef LOVELOCK_CONTRAST_H
#define LOVELOCK_CONTRAST_H

#include <math.h>
#include <stdint.h>

static double luminance(uint32_t c)
{
    static const double k[3] = { 0.0722, 0.7152, 0.2126 };
    double l = 0;
    for (int i = 0; i < 3; i++, c >>= 8) {
        double v = (c & 0xFF) / 255.0;
        l += k[i] * (v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4));
    }
    return l;
}

static double contrast(uint32_t a, uint32_t b)
{
    double x = luminance(a), y = luminance(b);
    return x > y ? (x + 0.05) / (y + 0.05) : (y + 0.05) / (x + 0.05);
}

#endif /* LOVELOCK_CONTRAST_H */
