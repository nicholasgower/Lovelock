/*
 * sdl_video_start.h - start SDL video, or fail when there is no real display.
 *
 * Without a display SDL2 can pick its "offscreen" driver by itself.  The
 * program would then run on with no window and no error, so that counts as a
 * failure here unless the user asked for a driver with SDL_VIDEODRIVER.
 */
#ifndef LOVELOCK_SDL_VIDEO_START_H
#define LOVELOCK_SDL_VIDEO_START_H

#include <SDL.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#define SDL_VIDEO_HELP \
    "Lovelock needs a graphical desktop with X11, or Wayland with XWayland, " \
    "and the libX11 and libXext libraries."
#else
#define SDL_VIDEO_HELP "Lovelock needs a graphical desktop."
#endif

/* 0 when ready; otherwise -1 with the reason in SDL_GetError(). */
static inline int sdl_video_start(void)
{
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return -1;
    const char *asked = getenv("SDL_VIDEODRIVER");
    const char *got = SDL_GetCurrentVideoDriver();
    if ((asked && *asked) || !got || strcmp(got, "offscreen") != 0) return 0;
    SDL_Quit();
    SDL_SetError("no display found");
    return -1;
}

#endif
