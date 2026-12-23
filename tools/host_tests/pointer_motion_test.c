/*
 * pointer_motion_test.c - pointer speed and acceleration (issue #50).
 *
 * host-test-sources: src/recomp/host/pointer_motion.c
 */
#include "host_test.h"
#include "recomp/host/pointer_motion.h"

/* A system pointer that the test moves and pointer_motion.c puts elsewhere. */
typedef struct { PointerMotion p; int x, y, w, h, fixed; unsigned long ms; } Sim;

static Sim sim(int speed, int accel, int x, int y)
{
    Sim s = { .x = x, .y = y, .w = 640, .h = 350, .ms = 1000 };
    int ox, oy;
    pointer_motion_configure(&s.p, speed, accel);
    CHECK(!pointer_motion_move(&s.p, x, y, s.w, s.h, s.ms, &ox, &oy));
    CHECK(ox == x && oy == y);
    return s;
}

static int step(Sim *s, int dx, int dy, unsigned long ms)
{
    int ox, oy, fx = s->x += dx, fy = s->y += dy, told = 0;
    s->ms += ms;
    if (pointer_motion_move(&s->p, fx, fy, s->w, s->h, s->ms, &ox, &oy)) {
        if (!s->fixed) { s->x = ox; s->y = oy; }
        told = pointer_motion_was_set(&s->p, fx, fy, s->x, s->y);
    } else
        CHECK(ox == fx && oy == fy);
    return told;
}

int main(void)
{
    PointerMotion p = { 0 };
    pointer_motion_configure(&p, 1, 0);
    CHECK(p.speed == POINTER_SPEED_MIN);
    pointer_motion_configure(&p, 9999, 0);
    CHECK(p.speed == POINTER_SPEED_MAX);
    pointer_motion_configure(&p, 100, 0);
    CHECK(!pointer_motion_active(&p));
    pointer_motion_configure(&p, 100, 1);
    CHECK(pointer_motion_active(&p));

    /* The default never sets the system pointer. */
    Sim s = sim(100, 0, 300, 100);
    for (int i = 0; i < 50; i++) {
        step(&s, i % 7 - 3, i % 5 - 2, 8);
        CHECK(!s.p.synced);
    }

    static const int speeds[] = { 25, 50, 75, 150, 200, 325, 400 };
    for (int i = 0; i < 7; i++) {
        /* Single steps add up to the exact distance, with no lost fractions. */
        s = sim(speeds[i], 0, 100, 100);
        for (int n = 0; n < 40; n++) step(&s, 1, n % 2, 8);
        CHECKF(s.x == 100 + 40 * speeds[i] / 100, "%d%%: x %d", speeds[i], s.x);
        CHECKF(s.y == 100 + 20 * speeds[i] / 100, "%d%%: y %d", speeds[i], s.y);
        /* and back again */
        for (int n = 0; n < 40; n++) step(&s, -1, -(n % 2), 8);
        CHECKF(s.x == 100 && s.y == 100, "%d%%: back at %d,%d", speeds[i], s.x, s.y);
    }

    /* A fast speed stops at the edges and turns back at once. */
    s = sim(400, 0, 600, 300);
    step(&s, 30, 20, 8);
    CHECK(s.x == 639 && s.y == 349);
    step(&s, -1, -1, 8);
    CHECK(s.x == 635 && s.y == 345);

    /* The pointer can leave the window, slowed or not, and is taken where it
     * comes back. */
    s = sim(25, 0, 3, 100);
    step(&s, -10, 0, 8);
    CHECK(s.x == -7 && !s.p.synced);
    step(&s, 200, 50, 8);
    CHECK(s.x == 193 && s.y == 150);
    step(&s, 8, 0, 8);
    CHECK(s.x == 195);

    /* Dropping (focus lost) takes the next position as it is. */
    pointer_motion_drop(&s.p);
    step(&s, 100, 0, 8);
    CHECK(s.x == 295);

    /* Acceleration: slow movements are exact, fast ones go up to twice as far. */
    CHECK(pointer_motion_boost(1, 16) == 1.0);
    CHECK(pointer_motion_boost(500, 1) == 2.0);
    CHECK(pointer_motion_boost(10, 0) == 2.0);
    for (int i = 1; i < 60; i++)
        CHECK(pointer_motion_boost(i, 10) >= pointer_motion_boost(i - 1, 10));
    s = sim(100, 1, 100, 100);
    for (int n = 0; n < 40; n++) step(&s, 1, 0, 16);
    CHECK(s.x == 140);
    step(&s, 40, 0, 8);
    CHECK(s.x == 220);

    /* A system that ignores the request: say so once, then keep hands off. */
    s = sim(200, 0, 100, 100);
    s.fixed = 1;
    int told = 0;
    for (int n = 0; n < 40; n++) told += step(&s, 2, 0, 8);
    CHECK(told == 1 && s.x == 180);
    CHECK(!pointer_motion_active(&s.p));

    return ht_finish("pointer_motion");
}
