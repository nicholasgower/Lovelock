/*
 * pointer_aid.h - a ring around the game's pointer and a larger copy of it
 * (issue #50).  See docs/QOL.md, "Pointer speed and visibility".
 *
 * The game draws its own small pointer into its frame, and still does.  This
 * module reads where and what it is, without writing anything, and makes a small
 * image that the backends draw over the scaled frame.  It is never part of the
 * game's frame, a screenshot or a save.
 */
#ifndef LOVELOCK_POINTER_AID_H
#define LOVELOCK_POINTER_AID_H

#include "host_present.h"
#include "host_widgets.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GUEST_CURSOR_MAX 32
#define GUEST_CURSOR_CLEAR 0xFF

/* The game's pointer.  px holds colours 0..15, or GUEST_CURSOR_CLEAR. */
typedef struct GuestCursor {
    int visible;
    int x, y;                   /* top-left pixel, which is also the hot spot */
    int w, h;                   /* 0 when the shape is not known */
    uint8_t px[GUEST_CURSOR_MAX * GUEST_CURSOR_MAX];
} GuestCursor;

/* planar: the video mode has 16 colours in four planes.  Pointer shapes of
 * other modes are stored differently and are left unknown. */
int guest_cursor_read(const uint8_t *mem, size_t size, int planar, GuestCursor *out);

/* All zero draws nothing. */
typedef struct PointerAidConfig {
    int halo;
    int size;                   /* 0 = the game's own, 1 = 2x, 2 = 3x */
} PointerAidConfig;

/* Zero-initialize. */
typedef struct PointerAid {
    HwSurface img;              /* straight alpha */
    int x, y;                   /* its top-left corner in client px */
    unsigned long frame;        /* changes with the image */
    /* What the image was made for. */
    PointerAidConfig cfg;
    GuestCursor cur;
    HostPresentRect rect;
    int frame_w, frame_h;
    uint8_t palette[48];
} PointerAid;

/* Bring the image and its place up to date.  Returns 1 when it is to be drawn.
 * Cheap when only the pointer moved. */
int pointer_aid_update(PointerAid *a, const PointerAidConfig *cfg,
                       const GuestCursor *cur, const uint8_t palette[48],
                       const HostPresentConfig *present, const HostPresentView *view);
/* Blend it into a w x h client area (RGB24), for runs without a window. */
void pointer_aid_composite_rgb24(const PointerAid *a, uint8_t *rgb, int w, int h);
void pointer_aid_free(PointerAid *a);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_POINTER_AID_H */
