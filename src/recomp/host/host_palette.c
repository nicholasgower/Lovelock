/* host_palette.c - see host_palette.h.
 *
 * Found by a search that kept every color close to the original while pushing all
 * pairs apart as a person with that color blindness sees them.  The checks are in
 * tools/host_tests/host_palette_test.c; run it after changing a color. */
#include "host_palette.h"

static const uint32_t g_colors[HOST_PALETTE_COUNT][16] = {
    {                           /* EGA */
        0x000000, 0x0000AA, 0x00AA00, 0x00AAAA,
        0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
        0x555555, 0x5555FF, 0x55FF55, 0x55FFFF,
        0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
    },
    {                           /* protanopia: no long-wave (red) cones */
        0x000000, 0x250086, 0x1C9800, 0x0797A5,
        0xA90000, 0xBC00A5, 0xAD5805, 0xB3B3B3,
        0x4E4E4E, 0x5D59FF, 0x09CB23, 0x09E6FB,
        0xFF5659, 0xFF81FF, 0xFFFF55, 0xFFFFFF
    },
    {                           /* deuteranopia: no middle-wave (green) cones */
        0x000000, 0x0800AC, 0x00AA00, 0x16A2A3,
        0xB71206, 0xA5018D, 0x692300, 0xAEAEAE,
        0x555555, 0x5655FF, 0x01FA81, 0x47FBFC,
        0xFC6782, 0xFF55FF, 0xFFFF2F, 0xFFFFFF
    },
    {                           /* tritanopia: no short-wave (blue) cones */
        0x000000, 0x0000AA, 0x0D7F00, 0x019FA0,
        0xAA0000, 0x842AB4, 0xAB6014, 0xAAAAAA,
        0x525252, 0x9853FD, 0x3DDD13, 0x3AFFFF,
        0xFF414A, 0xFE6CFF, 0xF2EB3D, 0xFFFFFF
    },
    {                           /* high contrast: text against its background */
        0x000000, 0x0000A7, 0x038A02, 0x2FBFC0,
        0x650100, 0xAA00AA, 0x7A3500, 0x959595,
        0x414141, 0x4A55FF, 0x57FF55, 0x56FFFE,
        0xFF5555, 0xFD51FC, 0xFFFF55, 0xFFFFFF
    }
};

const uint32_t *host_palette_colors(int palette)
{
    return g_colors[palette > 0 && palette < HOST_PALETTE_COUNT ? palette : 0];
}

uint32_t host_palette_map(int palette, uint32_t rgb)
{
    for (int i = 0; i < 16; i++)
        if (g_colors[0][i] == rgb) return host_palette_colors(palette)[i];
    return rgb;
}
