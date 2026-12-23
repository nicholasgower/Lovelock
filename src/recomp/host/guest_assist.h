/* guest_assist.h - carry out the assists of assist.h in the running game.  See
 * docs/ASSISTS.md for the guest functions and the evidence. */
#ifndef LOVELOCK_GUEST_ASSIST_H
#define LOVELOCK_GUEST_ASSIST_H

#ifdef __cplusplus
extern "C" {
#endif

struct CPU;

/* Entry of an observed guest function (g_observed_fns in runtime16.c).  Returns 1
 * if the function must not run; its return address is then already popped.  Does
 * nothing while no assist is on. */
int guest_assist_enter(struct CPU *cpu, const char *fn);

/* The energy assist was just switched on: show the energy now, not after the next
 * step.  Only queues (guest_command.h). */
void guest_assist_refresh(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_GUEST_ASSIST_H */
