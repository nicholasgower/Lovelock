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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#define SDL_VIDEO_HELP \
    "Lovelock needs a graphical desktop: X11 with the libX11 and libXext " \
    "libraries, or Wayland with libwayland, libxkbcommon and EGL."
#else
#define SDL_VIDEO_HELP "Lovelock needs a graphical desktop."
#endif

/* SDL's drivers without any output. */
static inline int sdl_driver_is_blind(const char *driver)
{
    return driver && (!strcmp(driver, "dummy") || !strcmp(driver, "offscreen"));
}

/* Call when SDL failed to start.  Players may have SDL_VIDEODRIVER=kmsdrm or
 * SDL_AUDIODRIVER=pipewire set for other games, and the SDL2 in the Linux
 * release has neither.  Wayland can fail too, if its libraries are missing.  If `var` asks for such a driver, clear it and return 1:
 * the caller then tries again and SDL chooses.  The drivers without any output
 * are only used on purpose, so those are never replaced. */
static inline int sdl_drop_driver(const char *var)
{
    const char *asked = SDL_getenv(var);
    if (!asked || !*asked || sdl_driver_is_blind(asked)) return 0;
    fprintf(stderr, "note: %s=%s does not work here (%s); choosing automatically\n",
            var, asked, SDL_GetError());
#ifdef _WIN32
    SDL_setenv(var, "", 1);     /* removes it */
#else
    unsetenv(var);
#endif
    return 1;
}

/* The SDL2 in the Linux release has OpenGL ES, because a Wayland window cannot be
 * drawn without it.  On X11 keep drawing without the graphics driver, as before.
 * An SDL2 with full OpenGL, such as a distribution's, chooses for itself.
 * SDL_RENDER_DRIVER and SDL_FRAMEBUFFER_ACCELERATION in the environment win. */
static inline void sdl_x11_keep_software(void)
{
#ifdef __linux__
    const char *got = SDL_GetCurrentVideoDriver();
    if (!got || strcmp(got, "x11")) return;
    for (int i = 0; i < SDL_GetNumRenderDrivers(); i++) {
        SDL_RendererInfo info;
        if (SDL_GetRenderDriverInfo(i, &info) == 0 && !strcmp(info.name, "opengl")) return;
    }
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
#endif
}

/* 0 when ready; otherwise -1 with the reason in SDL_GetError(). */
static inline int sdl_video_start(void)
{
#ifdef _WIN32
    /* As in the Win32 GDI window: the screen may turn off, and the click that
     * brings the window to the front also counts in the game. */
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#endif
    if (SDL_Init(SDL_INIT_VIDEO) != 0 &&
        (!sdl_drop_driver("SDL_VIDEODRIVER") || SDL_Init(SDL_INIT_VIDEO) != 0))
        return -1;
    sdl_x11_keep_software();
    const char *asked = SDL_getenv("SDL_VIDEODRIVER");
    const char *got = SDL_GetCurrentVideoDriver();
    if ((asked && *asked) || !got || !sdl_driver_is_blind(got)) return 0;
    SDL_Quit();
    SDL_SetError("no display found");
    return -1;
}

#endif
