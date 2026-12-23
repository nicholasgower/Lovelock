/*
 * host_palette.h - other colors for the game's 16 (issue #61, docs/VIDEO.md,
 * "Color sets").  They replace colors of the finished frame; the game's own
 * palette stays as it is.
 */
#ifndef LOVELOCK_HOST_PALETTE_H
#define LOVELOCK_HOST_PALETTE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* In the order of the names in host_settings.c. */
typedef enum HostPalette {
    HOST_PALETTE_ORIGINAL = 0,
    HOST_PALETTE_PROTANOPIA,
    HOST_PALETTE_DEUTERANOPIA,
    HOST_PALETTE_TRITANOPIA,
    HOST_PALETTE_HIGH_CONTRAST,
    HOST_PALETTE_COUNT
} HostPalette;

/* The 16 colors as 0xRRGGBB, in EGA order.  A bad value gives the original. */
const uint32_t *host_palette_colors(int palette);

/* What a color becomes.  A color that is not one of the original 16 stays. */
uint32_t host_palette_map(int palette, uint32_t rgb);

#ifdef __cplusplus
}
#endif

#endif
