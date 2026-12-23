/*
 * pointer_motion.h - pointer speed and acceleration (issue #50).
 * See docs/QOL.md, "Pointer speed and visibility".
 *
 * The game's pointer always sits where the system pointer is.  To change its
 * speed, each movement of the system pointer is measured, scaled, and the system
 * pointer is put at the result.  Both therefore stay together: every edge can be
 * reached, clicks land where the pointer is seen, and it leaves the window as
 * usual.
 *
 * This module does the arithmetic only.  The owner reads and sets the system
 * pointer, in the units of its mouse events.  At 100% without acceleration
 * nothing here runs.
 */
#ifndef LOVELOCK_POINTER_MOTION_H
#define LOVELOCK_POINTER_MOTION_H

#ifdef __cplusplus
extern "C" {
#endif

#define POINTER_SPEED_MIN 25
#define POINTER_SPEED_MAX 400

/* Zero-initialize, then configure. */
typedef struct PointerMotion {
    int speed;                  /* percent */
    int accel;
    int synced;                 /* the fields below are valid */
    double x, y;                /* wanted position, with fractions */
    int at_x, at_y;             /* where the system pointer was left */
    unsigned long ms;
    int refused;                /* times in a row that setting it had no effect */
    int broken;                 /* this system does not let us set it */
} PointerMotion;

/* Clamps speed to the range above. */
void pointer_motion_configure(PointerMotion *p, int speed, int accel);
/* Whether movements have to be scaled at all. */
int pointer_motion_active(const PointerMotion *p);
/* Take the next position as it is: the pointer was elsewhere meanwhile, or the
 * window lost the focus. */
void pointer_motion_drop(PointerMotion *p);

/* The system pointer is at x,y in a w x h client area.  Gives the position to use
 * and returns 1 when the system pointer has to be put there.  Outside the area
 * the position is passed through, so the pointer is never held back. */
int pointer_motion_move(PointerMotion *p, int x, int y, int w, int h,
                        unsigned long now_ms, int *out_x, int *out_y);
/* After setting it: from_x,from_y is where it was before, x,y where it is now.
 * Returns 1 once, when the system turns out to ignore the request; from then on
 * the pointer moves at the system's own speed. */
int pointer_motion_was_set(PointerMotion *p, int from_x, int from_y, int x, int y);

/* Extra factor for a movement of dist units in ms: 1 for slow, up to 2 for fast. */
double pointer_motion_boost(double dist, unsigned long ms);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_POINTER_MOTION_H */
