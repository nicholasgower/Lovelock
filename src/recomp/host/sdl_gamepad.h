/*
 * sdl_gamepad.h - SDL game controllers as input for host_gamepad.h.
 *
 * Only SDL2 builds have this.  SDL recognizes a controller by its mapping
 * database, which includes the Steam Deck and the gamepads Steam Input creates.
 */
#ifndef LOVELOCK_SDL_GAMEPAD_H
#define LOVELOCK_SDL_GAMEPAD_H

#ifdef __cplusplus
extern "C" {
#endif

union SDL_Event;

/* Look for gamepads from now on.  With test nonzero, real ones are ignored: a
 * scripted run must not depend on what is plugged in.  Does nothing if already
 * started.  log gets one line per event worth keeping.  Returns 0, or -1 if SDL
 * cannot do it. */
int sdl_gamepad_start(int test, void (*log)(const char *line));
/* Let go of everything and close all gamepads. */
void sdl_gamepad_stop(void);
/* Pass every event; others are ignored. */
void sdl_gamepad_event(const union SDL_Event *ev);

/* Tests: a gamepad SDL makes up.  Its events come from SDL like real ones. */
void sdl_gamepad_test_connect(int on);
void sdl_gamepad_test_button(int button, int down);     /* HOST_PAD_* */
void sdl_gamepad_test_axis(int axis, int value);        /* HOST_PAD_* */

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_SDL_GAMEPAD_H */