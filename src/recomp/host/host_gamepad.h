/*
 * host_gamepad.h - what gamepads do (issue #48).  See docs/GAMEPAD.md.
 *
 * The backend reports connections, buttons and axes.  This module merges all
 * gamepads into one, turns sticks and the directional pad into pointer movement,
 * arrow keys or menu steps, and gives everything held back when a gamepad goes
 * away.  What a button does is a binding in host_actions.h, not decided here.
 *
 * Nothing here knows about SDL or guest memory.  Main thread only.
 */
#ifndef LOVELOCK_HOST_GAMEPAD_H
#define LOVELOCK_HOST_GAMEPAD_H

#ifdef __cplusplus
extern "C" {
#endif

/* SDL_GameControllerButton + 1, then the triggers.  Buttons go by the letter
 * printed on them, so A is at the bottom on an Xbox pad and right on a Nintendo
 * one. */
typedef enum HostPadButton {
    HOST_PAD_NONE = 0,
    HOST_PAD_A, HOST_PAD_B, HOST_PAD_X, HOST_PAD_Y,
    HOST_PAD_BACK, HOST_PAD_GUIDE, HOST_PAD_START,
    HOST_PAD_LS, HOST_PAD_RS,           /* pressing a stick */
    HOST_PAD_LB, HOST_PAD_RB,
    HOST_PAD_UP, HOST_PAD_DOWN, HOST_PAD_LEFT, HOST_PAD_RIGHT,
    HOST_PAD_MISC, HOST_PAD_P1, HOST_PAD_P2, HOST_PAD_P3, HOST_PAD_P4,
    HOST_PAD_TOUCHPAD,
    HOST_PAD_LT, HOST_PAD_RT,
    HOST_PAD_COUNT
} HostPadButton;

/* SDL_GameControllerAxis. */
typedef enum HostPadAxis {
    HOST_PAD_LX = 0, HOST_PAD_LY, HOST_PAD_RX, HOST_PAD_RY,
    HOST_PAD_AXIS_LT, HOST_PAD_AXIS_RT,
    HOST_PAD_AXES
} HostPadAxis;

#define HOST_PADS_MAX 8

typedef struct HostPadOut {
    void *user;
    /* A button went down or up.  Directions come only while a menu is open, also
     * from the left stick, and with repeat set while held. */
    void (*button)(void *user, HostPadButton b, int down, int repeat);
    /* Move the pointer, in px of a 640 x 350 picture. */
    void (*pointer)(void *user, double dx, double dy);
    /* The right stick points another way: each -1, 0 or 1 (down is 1).  In a menu
     * it repeats while held. */
    void (*scroll)(void *user, int dx, int dy, int menu);
} HostPadOut;

/* Forget everything, without telling anyone. */
void host_pads_init(const HostPadOut *out);
/* deadzone in percent of the stick's travel, speed in percent of normal. */
void host_pads_config(int deadzone, int speed);

/* id is the backend's, unique among connected gamepads. */
int host_pad_add(int id);               /* 0, or -1 if there are too many */
void host_pad_remove(int id);           /* lets go of what it held */
int host_pad_count(void);
void host_pad_button(int id, HostPadButton b, int down);
void host_pad_axis(int id, HostPadAxis axis, int value);    /* -32768..32767 */

/* Call often.  menu is nonzero while an overlay page takes the input. */
void host_pads_tick(unsigned long now_ms, int menu);
/* The window lost the focus or gamepads were turned off.  Whatever is held counts
 * again only after it was let go. */
void host_pads_release_all(void);

/* "Start"; NULL if there is no such button. */
const char *host_pad_button_name(HostPadButton b);
HostPadButton host_pad_button_find(const char *name);   /* ignores case */

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_GAMEPAD_H */
