/* sdl_gamepad.c - see sdl_gamepad.h. */
#if defined(SIMEARTH_USE_SDL2) && !defined(__WIIU__)
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include "host_gamepad.h"
#include "sdl_gamepad.h"

#include <stdio.h>

/* host_gamepad.h uses SDL's numbers. */
typedef char same_buttons[(int)HOST_PAD_A == SDL_CONTROLLER_BUTTON_A + 1 &&
                          (int)HOST_PAD_START == SDL_CONTROLLER_BUTTON_START + 1 &&
                          (int)HOST_PAD_RIGHT == SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1
                          ? 1 : -1];
typedef char same_axes[(int)HOST_PAD_RY == SDL_CONTROLLER_AXIS_RIGHTY &&
                       (int)HOST_PAD_AXIS_RT == SDL_CONTROLLER_AXIS_TRIGGERRIGHT
                       ? 1 : -1];

static struct { SDL_GameController *c; SDL_JoystickID id; } g_open[HOST_PADS_MAX];
static int g_started, g_test;
static void (*g_log)(const char *line);

static void say(const char *what, const char *detail)
{
    char line[256];
    snprintf(line, sizeof line, "gamepad %s%s", what, detail ? detail : "");
    if (g_log) g_log(line);
}

static int is_virtual(int device)
{
#if SDL_VERSION_ATLEAST(2, 0, 14)
    return SDL_JoystickIsVirtual(device);
#else
    (void)device;
    return 0;
#endif
}

static void open_device(int device)
{
    if (!SDL_IsGameController(device) || (g_test && !is_virtual(device))) return;
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    int slot = -1;
    for (int i = 0; i < HOST_PADS_MAX; i++) {
        if (g_open[i].c && g_open[i].id == id) return;
        if (!g_open[i].c && slot < 0) slot = i;
    }
    if (slot < 0) return;
    SDL_GameController *c = SDL_GameControllerOpen(device);
    if (!c) {
        say("cannot be opened: ", SDL_GetError());
        return;
    }
    g_open[slot].c = c;
    g_open[slot].id = id;
    host_pad_add((int)id);
    const char *name = SDL_GameControllerName(c);
    say("connected: ", name ? name : "unknown");
}

static void close_slot(int i)
{
    if (!g_open[i].c) return;
    host_pad_remove((int)g_open[i].id);
    SDL_GameControllerClose(g_open[i].c);
    g_open[i].c = NULL;
    say("disconnected", NULL);
}

int sdl_gamepad_start(int test, void (*log)(const char *line))
{
    if (g_started) return 0;
    g_log = log;
    g_test = test;
    /* SDL then reports the gamepads that are already there as added. */
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        say("support is not available: ", SDL_GetError());
        return -1;
    }
    g_started = 1;
    return 0;
}

void sdl_gamepad_stop(void)
{
    if (!g_started) return;
    for (int i = 0; i < HOST_PADS_MAX; i++) close_slot(i);
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    g_started = 0;
}

void sdl_gamepad_event(const SDL_Event *ev)
{
    if (!g_started) return;
    switch (ev->type) {
        case SDL_CONTROLLERDEVICEADDED:
            open_device(ev->cdevice.which);
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            for (int i = 0; i < HOST_PADS_MAX; i++)
                if (g_open[i].c && g_open[i].id == ev->cdevice.which) close_slot(i);
            break;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
            if (ev->cbutton.button + 1 < HOST_PAD_LT)
                host_pad_button((int)ev->cbutton.which,
                                (HostPadButton)(ev->cbutton.button + 1),
                                ev->cbutton.state == SDL_PRESSED);
            break;
        case SDL_CONTROLLERAXISMOTION:
            host_pad_axis((int)ev->caxis.which, (HostPadAxis)ev->caxis.axis,
                          ev->caxis.value);
            break;
        default:
            break;
    }
}

/* ---- tests --------------------------------------------------------------- */

#if SDL_VERSION_ATLEAST(2, 0, 14)
static SDL_Joystick *test_joystick(void)
{
    for (int i = 0; i < HOST_PADS_MAX; i++)
        if (g_open[i].c) return SDL_GameControllerGetJoystick(g_open[i].c);
    return NULL;
}

void sdl_gamepad_test_connect(int on)
{
    if (!g_started) return;
    if (on) {
        if (SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                      SDL_CONTROLLER_AXIS_MAX,
                                      SDL_CONTROLLER_BUTTON_MAX, 0) < 0)
            say("test device failed: ", SDL_GetError());
        return;
    }
    for (int i = SDL_NumJoysticks() - 1; i >= 0; i--)
        if (is_virtual(i)) SDL_JoystickDetachVirtual(i);
}

void sdl_gamepad_test_button(int button, int down)
{
    if (test_joystick())
        SDL_JoystickSetVirtualButton(test_joystick(), button - 1, (Uint8)down);
}

void sdl_gamepad_test_axis(int axis, int value)
{
    /* A trigger rests at the lowest value of the joystick axis behind it. */
    if (axis >= HOST_PAD_AXIS_LT) value = value * 2 - 32767;
    if (test_joystick())
        SDL_JoystickSetVirtualAxis(test_joystick(), axis, (Sint16)value);
}
#else
void sdl_gamepad_test_connect(int on) { (void)on; }
void sdl_gamepad_test_button(int button, int down) { (void)button; (void)down; }
void sdl_gamepad_test_axis(int axis, int value) { (void)axis; (void)value; }
#endif
#else
typedef int sdl_gamepad_unused;         /* ISO C wants a declaration */
#endif