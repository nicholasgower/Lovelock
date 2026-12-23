/*
 * host_pointer.h - moves the game's pointer without a mouse.
 *
 * Gamepad sticks use it, and anything else that moves the pointer by a speed
 * instead of to a place can too.  It only does the arithmetic: the caller says
 * where the pointer is now and hands the result to the window code, which treats
 * it like mouse movement.  So a real mouse can take over at any time.
 */
#ifndef LOVELOCK_HOST_POINTER_H
#define LOVELOCK_HOST_POINTER_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HostPointer {
    double x, y;                /* with the part of a pixel not shown yet */
} HostPointer;                  /* zero-initialize */

/* Move by dx, dy inside a w x h picture.  *x, *y is where the pointer is now and
 * becomes the new place.  Returns 1 if that is another pixel.  Movement smaller
 * than a pixel adds up over calls, until something else moves the pointer. */
int host_pointer_move(HostPointer *p, int *x, int *y, double dx, double dy,
                      int w, int h);

/* Direction and strength of a stick at x, y (-32768..32767): *vx and *vy get a
 * vector of length 0..1.  Inside deadzone (percent of the full travel) it is 0,
 * and it grows smoothly from there.  Returns the length. */
double host_stick_vector(int x, int y, int deadzone, double *vx, double *vy);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_POINTER_H */
