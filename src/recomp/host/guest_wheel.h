/* Mouse wheel for the game's own windows; see guest_wheel.c. */
#ifndef GUEST_WHEEL_H
#define GUEST_WHEEL_H

#include "../cpu.h"

/* Give one wheel event to the guest window under x,y (guest pixels).  delta is
 * in notches, positive for wheel up.  Call only from the guest's INT 16h poll,
 * with nested polling blocked.  Returns 1 if the guest was asked to act. */
int guest_wheel(CPU *cpu, int x, int y, int delta);

/* Topmost game window at x,y (docs/GUEST_UI.md, "Window IDs"), or -1: none, or a
 * menu is open.  Only reads. */
int guest_window_at(CPU *cpu, int x, int y);

/* On by default.  When off, guest_wheel() ignores every event. */
void guest_wheel_set_enabled(int on);
int  guest_wheel_enabled(void);

#endif
