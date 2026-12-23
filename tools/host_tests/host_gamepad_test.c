/*
 * host_gamepad_test.c - deadzone, pointer movement, repeats, several gamepads,
 * and letting go of what a lost gamepad held.
 *
 * host-test-sources: src/recomp/host/host_gamepad.c
 * host-test-sources: src/recomp/host/host_pointer.c
 */
#include "host_test.h"
#include "recomp/host/host_gamepad.h"
#include "recomp/host/host_pointer.h"

static char g_log[512];
static double g_dx, g_dy;
static unsigned long g_now;

static void note(const char *s)
{
    size_t n = strlen(g_log);
    snprintf(g_log + n, sizeof g_log - n, "%s ", s);
}
static void on_button(void *u, HostPadButton b, int down, int repeat)
{
    char s[24];
    (void)u;
    snprintf(s, sizeof s, "%s%s", down ? repeat ? "*" : "+" : "-",
             host_pad_button_name(b));
    note(s);
}
static void on_pointer(void *u, double dx, double dy) { (void)u; g_dx += dx; g_dy += dy; }
static void on_scroll(void *u, int dx, int dy, int menu)
{
    char s[24];
    (void)u;
    snprintf(s, sizeof s, "%s%d,%d", menu ? "wheel" : "scroll", dx, dy);
    note(s);
}

static int log_is(const char *want)
{
    int same = !strcmp(g_log, want);
    if (!same) printf("log '%s', expected '%s'\n", g_log, want);
    g_log[0] = '\0';
    return same;
}

/* Run for ms in steps of 10. */
static void run(unsigned long ms, int menu)
{
    g_dx = g_dy = 0;
    for (unsigned long end = g_now + ms; g_now < end;) {
        g_now += 10;
        host_pads_tick(g_now, menu);
    }
}

static void setup(void)
{
    static const HostPadOut out = { NULL, on_button, on_pointer, on_scroll };
    host_pads_init(&out);
    g_log[0] = '\0';
    CHECK(host_pad_add(7) == 0);
    run(20, 0);
}

static int near(double a, double b) { return a > b - 0.02 && a < b + 0.02; }

static void test_stick(void)
{
    double x, y;
    CHECK(host_stick_vector(0, 0, 0, &x, &y) == 0 && x == 0 && y == 0);
    CHECK(host_stick_vector(6500, 0, 20, &x, &y) == 0);
    /* The deadzone is round: both axes just inside it can be outside. */
    CHECK(host_stick_vector(6000, 6000, 20, &x, &y) > 0 && near(x, y));
    CHECK(near(host_stick_vector(32767, 0, 20, &x, &y), 1) && near(x, 1) && y == 0);
    CHECK(near(host_stick_vector(-32768, 0, 20, &x, &y), 1) && near(x, -1));
    CHECK(near(host_stick_vector(0, 19660, 20, &x, &y), 0.5) && near(y, 0.5));
    /* A square stick's corner is not faster. */
    CHECK(near(host_stick_vector(32767, 32767, 20, &x, &y), 1) && near(x, 0.7071));
}

static void test_pointer(void)
{
    HostPointer p = { 0, 0 };
    int x = 320, y = 175;
    CHECK(host_pointer_move(&p, &x, &y, 10, -5, 640, 350) && x == 330 && y == 170);
    /* Less than a pixel at a time still arrives. */
    int moved = 0;
    for (int i = 0; i < 40; i++)
        moved += host_pointer_move(&p, &x, &y, 0.1, 0, 640, 350);
    CHECK(moved == 4 && x == 334 && y == 170);
    /* The mouse moved it. */
    x = 100, y = 20;
    CHECK(host_pointer_move(&p, &x, &y, 1, 0, 640, 350) && x == 101 && y == 20);
    CHECK(host_pointer_move(&p, &x, &y, -5000, 5000, 640, 350));
    CHECK(x == 0 && y == 349);
    CHECK(!host_pointer_move(&p, &x, &y, -1, 1, 640, 350));
}

static void test_game(void)
{
    setup();
    host_pad_button(7, HOST_PAD_A, 1);
    host_pad_button(7, HOST_PAD_A, 1);
    host_pad_button(7, HOST_PAD_A, 0);
    host_pad_button(8, HOST_PAD_A, 1);          /* not connected */
    CHECK(log_is("+A -A "));

    /* Triggers are buttons with some play. */
    host_pad_axis(7, HOST_PAD_AXIS_LT, 12000);
    CHECK(log_is(""));
    host_pad_axis(7, HOST_PAD_AXIS_LT, 20000);
    host_pad_axis(7, HOST_PAD_AXIS_LT, 12000);
    CHECK(log_is("+LT "));
    host_pad_axis(7, HOST_PAD_AXIS_LT, 0);
    CHECK(log_is("-LT "));

    host_pad_axis(7, HOST_PAD_LX, 32767);
    run(1000, 0);
    CHECK(g_dx > 390 && g_dx < 410 && g_dy == 0);
    host_pads_config(20, 50);
    run(1000, 0);
    CHECK(g_dx > 190 && g_dx < 210);
    host_pads_config(20, 100);
    host_pad_axis(7, HOST_PAD_LX, 19660);       /* half: a quarter of the speed */
    run(1000, 0);
    CHECK(g_dx > 90 && g_dx < 110);
    /* No jump after a stall. */
    g_dx = 0;
    host_pad_axis(7, HOST_PAD_LX, 32767);
    host_pads_tick(g_now += 5000, 0);
    CHECK(g_dx > 0 && g_dx < 25);
    host_pad_axis(7, HOST_PAD_LX, 3000);
    run(100, 0);
    CHECK(g_dx == 0);

    /* The directional pad starts slow, and moves diagonally. */
    host_pad_button(7, HOST_PAD_LEFT, 1);
    run(50, 0);
    CHECK(g_dx < 0 && g_dx > -6);
    run(1000, 0);
    CHECK(g_dx < -250);
    host_pad_button(7, HOST_PAD_DOWN, 1);
    run(500, 0);
    CHECK(g_dx < 0 && near(g_dx, -g_dy));
    host_pad_button(7, HOST_PAD_LEFT, 0);
    host_pad_button(7, HOST_PAD_DOWN, 0);
    CHECK(log_is(""));                          /* never sent as buttons */

    host_pad_axis(7, HOST_PAD_RY, -32768);
    run(500, 0);
    host_pad_axis(7, HOST_PAD_RY, 0);
    run(20, 0);
    CHECK(log_is("scroll0,-1 scroll0,0 "));
}

static void test_menu(void)
{
    setup();
    host_pad_button(7, HOST_PAD_DOWN, 1);
    run(30, 0);
    /* Held from before the menu opened: it must not move there. */
    run(1000, 1);
    CHECK(log_is("") && g_dy == 0);
    host_pad_button(7, HOST_PAD_DOWN, 0);
    run(20, 1);
    host_pad_button(7, HOST_PAD_DOWN, 1);
    run(100, 1);
    CHECK(log_is("+Down -Down "));
    run(540, 1);
    CHECK(log_is("*Down -Down *Down -Down *Down -Down "));
    host_pad_button(7, HOST_PAD_DOWN, 0);
    run(20, 1);
    host_pad_axis(7, HOST_PAD_LX, -32768);
    run(50, 1);
    host_pad_axis(7, HOST_PAD_LX, 0);
    run(50, 1);
    CHECK(log_is("+Left -Left "));
    host_pad_axis(7, HOST_PAD_RY, 32767);
    run(450, 1);
    CHECK(log_is("wheel0,1 wheel0,1 "));
    run(30, 0);                                 /* still held as it closes */
    CHECK(log_is("") && g_dx == 0 && g_dy == 0);
}

static void test_lost(void)
{
    setup();
    CHECK(host_pad_add(9) == 0 && host_pad_count() == 2);
    host_pad_button(7, HOST_PAD_A, 1);
    host_pad_button(9, HOST_PAD_A, 1);
    host_pad_button(7, HOST_PAD_X, 1);
    host_pad_axis(7, HOST_PAD_RX, 32767);
    host_pad_axis(7, HOST_PAD_LX, 32767);
    run(20, 0);
    CHECK(log_is("+A +X scroll1,0 "));
    host_pad_remove(7);
    run(20, 0);
    CHECK(log_is("-X scroll0,0 ") && g_dx == 0);
    host_pad_remove(9);
    CHECK(log_is("-A ") && host_pad_count() == 0);
    host_pad_remove(9);
    run(20, 0);
    CHECK(log_is(""));

    /* The same with the focus.  Buttons still held then do nothing. */
    setup();
    host_pad_button(7, HOST_PAD_A, 1);
    host_pad_axis(7, HOST_PAD_LX, 32767);
    host_pad_axis(7, HOST_PAD_RY, 32767);
    run(20, 0);
    host_pads_release_all();
    CHECK(log_is("+A scroll0,1 -A scroll0,0 "));
    run(50, 0);
    CHECK(log_is("") && g_dx == 0);
    host_pad_button(7, HOST_PAD_A, 0);
    host_pad_button(7, HOST_PAD_A, 1);
    host_pad_axis(7, HOST_PAD_LX, 0);
    run(20, 0);
    host_pad_axis(7, HOST_PAD_LX, 32767);
    run(20, 0);
    CHECK(log_is("+A ") && g_dx > 0);

    setup();
    for (int i = 0; i < HOST_PADS_MAX - 1; i++) CHECK(host_pad_add(100 + i) == 0);
    CHECK(host_pad_add(200) == -1 && host_pad_add(100) == 0);
}

/* Presses that begin and end between two ticks, in a menu. */
static void test_short_press(void)
{
    setup();
    run(20, 1);
    for (int i = 0; i < 2; i++) {
        host_pad_button(7, HOST_PAD_DOWN, 1);
        host_pad_button(7, HOST_PAD_DOWN, 0);
    }
    host_pad_button(7, HOST_PAD_A, 1);
    host_pad_button(7, HOST_PAD_A, 0);
    run(1000, 1);
    CHECK(log_is("+Down -Down +Down -Down +A -A "));
}

int main(void)
{
    CHECK(host_pad_button_find("start") == HOST_PAD_START);
    CHECK(host_pad_button_find("rt") == HOST_PAD_RT);
    CHECK(host_pad_button_find("St") == HOST_PAD_NONE);
    CHECK(!host_pad_button_name(HOST_PAD_NONE) && !host_pad_button_name(HOST_PAD_COUNT));
    test_stick();
    test_pointer();
    test_game();
    test_menu();
    test_lost();
    test_short_press();
    return ht_finish("host_gamepad_test");
}