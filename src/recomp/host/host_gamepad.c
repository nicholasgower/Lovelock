/* host_gamepad.c - see host_gamepad.h. */
#include "host_gamepad.h"
#include "host_pointer.h"

#include <ctype.h>
#include <string.h>

#define FULL_SPEED      400.0   /* px per second with the stick pushed fully */
#define DPAD_SLOW       0.15    /* the directional pad starts slow, for aiming, */
#define DPAD_RAMP_MS    700ul   /* and reaches full speed after this */
#define TICK_MAX_MS     50ul    /* after a stall the pointer must not jump */
#define REPEAT_FIRST_MS 400ul
#define REPEAT_MS       110ul
#define TRIGGER_DOWN    16000   /* apart, so that a trembling finger is quiet */
#define TRIGGER_UP      10000
#define MENU_TILT       0.35    /* stick strength that counts as a direction */

#define BIT(b) (1ul << (b))
#define DIRECTIONS (BIT(HOST_PAD_UP) | BIT(HOST_PAD_DOWN) | \
                    BIT(HOST_PAD_LEFT) | BIT(HOST_PAD_RIGHT))

typedef struct Pad {
    int used, id;
    unsigned long held;
    unsigned long ignore;       /* held since before a release_all */
    int axis[HOST_PAD_AXES];
} Pad;

/* Something that repeats while it is held in a menu. */
typedef struct Repeat { unsigned long next; int code; } Repeat;

static struct {
    HostPadOut out;
    int deadzone, speed;
    Pad pad[HOST_PADS_MAX];
    unsigned long down;         /* buttons reported as down */
    unsigned long last_ms, dpad_ms;
    int ticking, dpad_moving;
    int menu;
    int wait_left, wait_right;  /* until neutral: held from before a change */
    Repeat nav, scroll;
    int scroll_x, scroll_y;
} g;

static const char *const g_names[HOST_PAD_COUNT] = {
    NULL, "A", "B", "X", "Y", "Back", "Guide", "Start", "LS", "RS", "LB", "RB",
    "Up", "Down", "Left", "Right", "Misc", "P1", "P2", "P3", "P4", "Touchpad",
    "LT", "RT"
};

const char *host_pad_button_name(HostPadButton b)
{
    return b > HOST_PAD_NONE && b < HOST_PAD_COUNT ? g_names[b] : NULL;
}

HostPadButton host_pad_button_find(const char *name)
{
    for (int b = 1; b < HOST_PAD_COUNT; b++) {
        const char *a = name, *n = g_names[b];
        while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*n))
            a++, n++;
        if (!*a && !*n) return (HostPadButton)b;
    }
    return HOST_PAD_NONE;
}

void host_pads_init(const HostPadOut *out)
{
    memset(&g, 0, sizeof g);
    g.out = *out;
    host_pads_config(20, 100);
}

void host_pads_config(int deadzone, int speed)
{
    g.deadzone = deadzone;
    g.speed = speed;
}

/* ---- buttons ------------------------------------------------------------- */

static Pad *pad_find(int id)
{
    for (int i = 0; i < HOST_PADS_MAX; i++)
        if (g.pad[i].used && g.pad[i].id == id) return &g.pad[i];
    return NULL;
}

/* Report what changed.  A button that two gamepads hold is one button. */
static void buttons_update(void)
{
    unsigned long now = 0;
    for (int i = 0; i < HOST_PADS_MAX; i++)
        if (g.pad[i].used) now |= g.pad[i].held & ~g.pad[i].ignore;
    now &= ~DIRECTIONS;                 /* host_pads_tick() reads those */
    for (int b = 1; b < HOST_PAD_COUNT; b++) {
        unsigned long bit = BIT(b);
        if (!((now ^ g.down) & bit)) continue;
        g.down ^= bit;                  /* first: the call may release all */
        g.out.button(g.out.user, (HostPadButton)b, (now & bit) != 0, 0);
    }
}

int host_pad_add(int id)
{
    if (pad_find(id)) return 0;
    for (int i = 0; i < HOST_PADS_MAX; i++) {
        if (g.pad[i].used) continue;
        memset(&g.pad[i], 0, sizeof g.pad[i]);
        g.pad[i].used = 1;
        g.pad[i].id = id;
        return 0;
    }
    return -1;
}

static void scroll_to(int dx, int dy, int menu)
{
    if (dx == g.scroll_x && dy == g.scroll_y) return;
    g.scroll_x = dx;
    g.scroll_y = dy;
    g.out.scroll(g.out.user, dx, dy, menu);
}

void host_pad_remove(int id)
{
    Pad *p = pad_find(id);
    if (!p) return;
    p->used = 0;
    buttons_update();
    if (!host_pad_count() && !g.menu) scroll_to(0, 0, 0);
}

int host_pad_count(void)
{
    int n = 0;
    for (int i = 0; i < HOST_PADS_MAX; i++) n += g.pad[i].used;
    return n;
}

static void menu_press(HostPadButton b);

void host_pad_button(int id, HostPadButton b, int down)
{
    Pad *p = pad_find(id);
    if (!p || b <= HOST_PAD_NONE || b >= HOST_PAD_COUNT) return;
    if (down) {
        p->held |= BIT(b);
    } else {
        p->held &= ~BIT(b);
        p->ignore &= ~BIT(b);
    }
    buttons_update();
    if (down) menu_press(b);
}

void host_pad_axis(int id, HostPadAxis axis, int value)
{
    Pad *p = pad_find(id);
    if (!p || axis < 0 || axis >= HOST_PAD_AXES) return;
    p->axis[axis] = value;
    if (axis < HOST_PAD_AXIS_LT) return;
    HostPadButton b = axis == HOST_PAD_AXIS_LT ? HOST_PAD_LT : HOST_PAD_RT;
    int held = (p->held & BIT(b)) != 0;
    if (value > TRIGGER_DOWN && !held) host_pad_button(id, b, 1);
    else if (value < TRIGGER_UP && held) host_pad_button(id, b, 0);
}

void host_pads_release_all(void)
{
    for (int i = 0; i < HOST_PADS_MAX; i++) g.pad[i].ignore = g.pad[i].held;
    buttons_update();
    if (!g.menu) scroll_to(0, 0, 0);
    g.scroll_x = g.scroll_y = 0;
    g.wait_left = g.wait_right = 1;
    g.ticking = 0;
}

/* ---- sticks and the directional pad -------------------------------------- */

/* The stick of all gamepads that is pushed furthest, and how far (0..1). */
static double stick(HostPadAxis x, double *vx, double *vy)
{
    double best = 0;
    *vx = *vy = 0;
    for (int i = 0; i < HOST_PADS_MAX; i++) {
        double a, b, len;
        const Pad *p = &g.pad[i];
        if (!p->used) continue;
        len = host_stick_vector(p->axis[x], p->axis[x + 1], g.deadzone, &a, &b);
        if (len <= best) continue;
        best = len;
        *vx = a;
        *vy = b;
    }
    return best;
}

static void dpad(int *dx, int *dy)
{
    unsigned long d = 0;
    for (int i = 0; i < HOST_PADS_MAX; i++)
        if (g.pad[i].used) d |= g.pad[i].held & ~g.pad[i].ignore;
    *dx = !!(d & BIT(HOST_PAD_RIGHT)) - !!(d & BIT(HOST_PAD_LEFT));
    *dy = !!(d & BIT(HOST_PAD_DOWN)) - !!(d & BIT(HOST_PAD_UP));
}

/* The one direction a menu goes, or HOST_PAD_NONE. */
static HostPadButton direction(double x, double y)
{
    double ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    if (ax < MENU_TILT && ay < MENU_TILT) return HOST_PAD_NONE;
    if (ay >= ax) return y < 0 ? HOST_PAD_UP : HOST_PAD_DOWN;
    return x < 0 ? HOST_PAD_LEFT : HOST_PAD_RIGHT;
}

/* Is it time for code (0 = nothing held)?  1 = first, 2 = again. */
static int repeat_due(Repeat *r, int code, unsigned long now)
{
    if (code != r->code) {
        r->code = code;
        r->next = now + REPEAT_FIRST_MS;
        return code != 0;
    }
    if (!code || (long)(now - r->next) < 0) return 0;
    r->next = now + REPEAT_MS;
    return 2;
}

static void menu_move(HostPadButton b, int repeat)
{
    g.out.button(g.out.user, b, 1, repeat);
    g.out.button(g.out.user, b, 0, 0);
}

/* The directional pad acts at once in a menu: a short press can be over by the
 * next tick, which then only repeats it. */
static void menu_press(HostPadButton b)
{
    int dx, dy;
    if (!g.menu || g.wait_left || !(BIT(b) & DIRECTIONS)) return;
    dpad(&dx, &dy);
    if (direction(dx, dy) != b) return;
    g.nav.code = b;
    g.nav.next = g.last_ms + REPEAT_FIRST_MS;
    menu_move(b, 0);
}

static void menu_tick(unsigned long now, double lx, double ly, double rx, double ry)
{
    HostPadButton b = direction(lx, ly);
    int due = repeat_due(&g.nav, b, now);
    if (due) menu_move(b, due == 2);
    b = direction(rx, ry);
    if (!repeat_due(&g.scroll, b, now)) return;
    g.out.scroll(g.out.user, (b == HOST_PAD_RIGHT) - (b == HOST_PAD_LEFT),
                 (b == HOST_PAD_DOWN) - (b == HOST_PAD_UP), 1);
}

static void game_tick(unsigned long now, unsigned long ms, double lx, double ly,
                      double tilt, int dx, int dy, double rx, double ry)
{
    double speed = FULL_SPEED * g.speed / 100.0 * (double)ms / 1000.0;
    if (dx || dy) {
        if (!g.dpad_moving) g.dpad_ms = now;
        unsigned long t = now - g.dpad_ms;
        double part = t >= DPAD_RAMP_MS ? 1 :
                      DPAD_SLOW + (1 - DPAD_SLOW) * (double)t / DPAD_RAMP_MS;
        if (dx && dy) part *= 0.7071;
        lx = dx * part;
        ly = dy * part;
    } else {
        /* Squared: small movements stay precise. */
        lx *= tilt;
        ly *= tilt;
    }
    g.dpad_moving = dx || dy;
    if (ms && (lx != 0 || ly != 0))
        g.out.pointer(g.out.user, lx * speed, ly * speed);
    scroll_to((rx > MENU_TILT) - (rx < -MENU_TILT),
              (ry > MENU_TILT) - (ry < -MENU_TILT), 0);
}

void host_pads_tick(unsigned long now_ms, int menu)
{
    double lx, ly, rx, ry, tilt;
    int dx, dy;
    unsigned long ms = g.ticking ? now_ms - g.last_ms : 0;
    menu = menu != 0;
    if (g.ticking && !ms && menu == g.menu) return;
    if (ms > TICK_MAX_MS) ms = TICK_MAX_MS;
    g.last_ms = now_ms;
    g.ticking = 1;
    if (menu != g.menu) {
        /* A direction held across the change belongs to what was there before. */
        if (menu) scroll_to(0, 0, 0);
        g.menu = menu;
        g.scroll_x = g.scroll_y = 0;
        g.wait_left = g.wait_right = 1;
    }
    tilt = stick(HOST_PAD_LX, &lx, &ly);
    dpad(&dx, &dy);
    if (tilt == 0 && !dx && !dy) g.wait_left = 0;
    if (stick(HOST_PAD_RX, &rx, &ry) == 0) g.wait_right = 0;
    if (g.wait_left) lx = ly = dx = dy = 0;
    if (g.wait_right) rx = ry = 0;
    if (menu) menu_tick(now_ms, dx ? dx : lx, dy ? dy : ly, rx, ry);
    else game_tick(now_ms, ms, lx, ly, tilt, dx, dy, rx, ry);
}
