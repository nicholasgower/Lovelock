/*
 * png_write.h - dependency-free PNG encoder for host-side image export.
 *
 * Pure C with no platform, guest or video dependencies, so any host feature
 * that has a top-down RGB24 buffer can use it.
 */
#ifndef LOVELOCK_HOST_PNG_WRITE_H
#define LOVELOCK_HOST_PNG_WRITE_H

#include <stddef.h>
#include <stdint.h>

/* Largest accepted width/height; keeps every size computation in range. */
#define PNG_WRITE_MAX_DIM 16384

/* Encode a top-down, tightly packed RGB24 image as an 8-bit truecolour PNG.
 * On success returns 0 and stores a malloc()ed buffer in *out (caller frees)
 * and its length in *out_len.  Returns -1 on bad arguments or no memory. */
int png_encode_rgb(const uint8_t *rgb, int w, int h,
                   uint8_t **out, size_t *out_len);

#endif
