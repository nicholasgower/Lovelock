/* Game-free check: can this SDL2 build open an X11 window and play through
 * PulseAudio?  Linked the way the packaged Linux programs are; used by
 * tools/linux_package_test.py.  Prints one result per line; exit 0 if all work. */
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <stdio.h>
#include <string.h>

static volatile int g_calls;

static void SDLCALL tone(void *user, Uint8 *stream, int len)
{
    static unsigned t;
    Sint16 *s = (Sint16 *)stream;
    (void)user;
    for (int i = 0; i < len / 2; i++, t++) s[i] = (t / 50) & 1 ? 6000 : -6000;
    g_calls++;
}

int main(void)
{
    int bad = 0;
    setvbuf(stdout, NULL, _IONBF, 0);
    SDL_SetMainReady();

    int rc = SDL_VideoInit("x11");
    printf("SDL_VideoInit(\"x11\") = %d %s\n", rc, rc ? SDL_GetError() : "");
    if (rc == 0) {
        SDL_Window *w = SDL_CreateWindow("Lovelock SDL probe", 40, 40, 320, 200, 0);
        printf("window = %s driver=%s\n", w ? "ok" : SDL_GetError(),
               SDL_GetCurrentVideoDriver());
        SDL_Surface *s = w ? SDL_GetWindowSurface(w) : NULL;
        if (s) {
            SDL_FillRect(s, NULL, SDL_MapRGB(s->format, 200, 40, 90));
            for (int i = 0; i < 20; i++) {
                SDL_PumpEvents();
                SDL_UpdateWindowSurface(w);
                SDL_Delay(50);
            }
        }
        printf("surface = %s\n", s ? "ok" : SDL_GetError());
        if (!w || !s) bad = 1;
    } else {
        bad = 1;
    }

    rc = SDL_AudioInit("pulseaudio");
    printf("SDL_AudioInit(\"pulseaudio\") = %d %s\n", rc, rc ? SDL_GetError() : "");
    if (rc == 0) {
        SDL_AudioSpec want, have;
        SDL_zero(want);
        want.freq = 44100;
        want.format = AUDIO_S16SYS;
        want.channels = 1;
        want.samples = 1024;
        want.callback = tone;
        SDL_AudioDeviceID d = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        printf("audio device = %s\n", d ? "ok" : SDL_GetError());
        if (d) {
            SDL_PauseAudioDevice(d, 0);
            SDL_Delay(3000);
            SDL_CloseAudioDevice(d);
        }
        printf("audio callbacks = %d\n", g_calls);
        if (!d || g_calls < 5) bad = 1;
        SDL_AudioQuit();
    } else {
        bad = 1;
    }
    printf("probe %s\n", bad ? "FAILED" : "OK");
    return bad;
}
