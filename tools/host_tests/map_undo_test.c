/*
 * map_undo_test.c - undo and redo of land edits against a stand-in for the
 * game's edit function, simulation step and main loop.
 *
 * host-test-sources: src/recomp/host/map_undo.c src/recomp/host/assist.c
 * host-test-sources: src/recomp/host/guest_command.c
 * host-test-sources: src/recomp/host/host_text.c
 */
#include "host_test.h"
#include "recomp/runtime16.h"
#include "recomp/host/assist.h"
#include "recomp/host/guest_command.h"
#include "recomp/host/map_undo.h"

#define DG(off)     (0x51690u + (off))
#define PL(off)     (0x3B2D0u + (off))
#define CELL(i)     PL(0x06BDu + 2u * (i))
#define LIFE(i)     PL(0xBF08u + (i))
#define PRNG        DG(0x0AB4u)
#define SCALE       DG(0x0ABEu)
#define SEA         DG(0x0ACEu)
#define ENERGY      DG(0x0D00u)
#define BUDGET      DG(0x0D04u)
#define ITEM        DG(0x0D1Au)
#define TOOL        DG(0x138Cu)
#define COAST       PL(0xB6E3u)
#define EVENT       0x9000u         /* offset of the mouse event in SS */

enum { ALTITUDE = 5, DISASTER = 6, PAINT = 8 };

static CPU g_cpu;
static uint8_t *g_start, *g_edited;
static RuntimeMainLoopHook g_hook;
static unsigned long g_now;
static struct {
    int first, n;           /* cells the next stroke changes */
    unsigned cost;
    int ran, redraws;
    int off;                /* the option is switched off during the stroke */
} guest;

int trace_enabled(void) { return 0; }
void trace_log(const char *fmt, ...) { (void)fmt; }
void recomp_run_tail(CPU *cpu) { (void)cpu; }
int runtime_set_main_loop_hook(RuntimeMainLoopHook hook, int on)
{
    g_hook = on ? hook : NULL;
    return 0;
}

static uint16_t get16(uint32_t a)
{
    return (uint16_t)(g_cpu.mem[a] | g_cpu.mem[a + 1] << 8);
}

static void put16(uint32_t a, unsigned v)
{
    g_cpu.mem[a] = (uint8_t)v;
    g_cpu.mem[a + 1] = (uint8_t)(v >> 8);
}

/* What edit_tool_stroke does to the planet. */
static void native_stroke(void)
{
    guest.ran++;
    if (get16(BUDGET) < get16(ENERGY) + guest.cost && get16(BUDGET + 2) != 0xFFFF)
        return;
    put16(ENERGY, get16(ENERGY) + guest.cost);
    for (int i = guest.first; i < guest.first + guest.n; i++) {
        unsigned v = get16(CELL(i));
        if (get16(TOOL) == PAINT) {
            put16(CELL(i), (v & 0xFF1Fu) | 5u << 5);
        } else if (get16(TOOL) == ALTITUDE) {
            unsigned alt = (v & 0x1Fu) + (get16(ITEM) == 0x8F ? -1 : 1);
            put16(CELL(i), alt | (alt <= get16(SEA) ? 0x8000u : 0));
            g_cpu.mem[LIFE(i)] = 0;
            g_cpu.mem[PRNG + (i & 7)] ^= 0x5A;
            g_cpu.mem[COAST] = 1;
        } else {
            g_cpu.mem[PL(0xB706u + (unsigned)i)] = 0x3F;
        }
    }
    g_cpu.mem[DG(0x138E)] = 1;
}

int recomp_dispatch(CPU *cpu, unsigned seg, unsigned off)
{
    if (seg == 0x2E55 && off == 0x027B) {
        CHECK(map_undo_guest_enter(cpu, "ovl26_2E7CB") == 0);   /* nested */
        native_stroke();
        if (guest.off) map_undo_enable(0);
    } else {
        CHECK((seg == 0x054B && off == 0x0395) || (seg == 0x0862 && off == 0x1975));
        guest.redraws++;
    }
    cpu->sp = (uint16_t)(cpu->sp + 4);
    return 1;
}

/* The player presses the button with a tool selected. */
static void stroke_keys(int tool, int first, int n, int shift, int mask)
{
    put16(TOOL, (unsigned)tool);
    guest.first = first;
    guest.n = n;
    uint16_t sp = g_cpu.sp;
    uint32_t event = ((uint32_t)g_cpu.ss << 4) + EVENT;
    g_cpu.mem[event + 2] = (uint8_t)shift;
    g_cpu.mem[event + 7] = (uint8_t)mask;
    push16(&g_cpu, g_cpu.ss);
    push16(&g_cpu, EVENT);
    push16(&g_cpu, 0x29D9);
    push16(&g_cpu, 0xFFFF);
    int before = guest.ran;
    if (map_undo_guest_enter(&g_cpu, "ovl26_2E7CB")) {
        CHECK(guest.ran == before + 1);
    } else {
        native_stroke();
        g_cpu.sp = (uint16_t)(g_cpu.sp + 4);
    }
    CHECK(guest.ran == before + 1);
    CHECK(g_cpu.sp == (uint16_t)(sp - 4));
    g_cpu.sp = sp;
}

static void stroke(int tool, int first, int n) { stroke_keys(tool, first, n, 0, 2); }

static int call(CPU *cpu, GuestCmdCall fn, void *user) { return fn(user, cpu); }

static void main_loop(void)
{
    GuestCmdPort port = { &g_cpu, get16(SCALE) != 0, 1, NULL, call };
    g_now += 10;
    guest_command_pump(&port, g_now);
    if (g_hook) g_hook(&g_cpu);
}

static void step(void) { map_undo_guest_enter(&g_cpu, "fn_0D93F"); }

static const char *press(int redo)
{
    map_undo_request(redo);
    main_loop();
    main_loop();
    const char *s = map_undo_take_notice();
    CHECK(map_undo_take_notice() == NULL);
    return s ? s : "";
}

static int says(const char *text, const char *part) { return strstr(text, part) != NULL; }
static int same(const uint8_t *image) { return !memcmp(g_cpu.mem, image, 0x60000); }
static void keep(uint8_t *image) { memcpy(image, g_cpu.mem, MEM_SIZE); }

static void setup(int on)
{
    map_undo_reset();
    guest_command_reset();
    memset(&guest, 0, sizeof guest);
    memset(g_cpu.mem, 0, MEM_SIZE);
    guest.cost = 50;
    g_cpu.ds = 0x5169;
    g_cpu.ss = 0x7000;
    g_cpu.sp = 0x8000;
    for (int i = 0; i < 8192; i++) {
        unsigned alt = 2u + (unsigned)i % 28u;
        put16(CELL(i), alt | (alt <= 10 ? 0x8000u : 3u << 5));
        g_cpu.mem[LIFE(i)] = (uint8_t)(i * 7);
    }
    for (int i = 0; i < 10; i++) g_cpu.mem[PRNG + i] = (uint8_t)(i + 1);
    put16(SCALE, 1);
    put16(SEA, 10);
    put16(BUDGET, 5000);
    put16(ENERGY, 100);
    put16(ITEM, 0x8E);
    g_cpu.mem[DG(0x138E)] = 1;
    map_undo_enable(on);
    main_loop();
    keep(g_start);
}

static void test_exact(void)
{
    setup(1);
    CHECK(says(press(0), "Nothing to undo") && same(g_start));
    stroke(ALTITUDE, 100, 40);
    put16(ITEM, 0x8F);
    keep(g_start);                  /* the tool is not part of the planet */
    stroke(ALTITUDE, 120, 10);      /* over the first one */
    put16(TOOL, PAINT);
    stroke(PAINT, 110, 30);
    keep(g_edited);
    CHECK(map_undo_count(0) == 3);
    CHECK(says(press(0), "Undone: Paint land"));
    CHECK(says(press(0), "Undone: Lower land"));
    put16(TOOL, ALTITUDE);
    CHECK(same(g_start));
    CHECK(says(press(0), "Undone: Raise land"));
    CHECK(get16(ENERGY) == 100 && g_cpu.mem[COAST] == 0 && g_cpu.mem[PRNG] == 1);
    CHECK(guest.redraws == 6);
    CHECK(says(press(0), "Nothing to undo"));
    for (int i = 0; i < 3; i++) CHECK(says(press(1), "Redone"));
    put16(TOOL, PAINT);
    CHECK(same(g_edited));
    CHECK(says(press(1), "Nothing to redo"));
    /* A new edit ends redo. */
    press(0);
    press(0);
    stroke(PAINT, 7000, 3);
    CHECK(map_undo_count(0) == 2 && map_undo_count(1) == 0);
}

static void test_off(void)
{
    setup(0);
    stroke(PAINT, 50, 5);
    keep(g_edited);
    CHECK(says(press(0), "Undo is off") && same(g_edited));
    CHECK(!g_hook && !guest_command_busy() && guest.redraws == 0);
    /* Switching it off forgets; also in the middle of a stroke. */
    map_undo_enable(1);
    stroke(PAINT, 60, 5);
    CHECK(map_undo_count(0) == 1);
    map_undo_enable(0);
    map_undo_enable(1);
    CHECK(map_undo_count(0) == 0);
    guest.off = 1;
    stroke(PAINT, 70, 5);
    CHECK(map_undo_count(0) == 0);
}

/* The simulation changed some of the cells. */
static void test_changed(void)
{
    setup(1);
    stroke(ALTITUDE, 100, 10);
    step();
    main_loop();
    g_cpu.mem[COAST] = 0;           /* the currents were rebuilt */
    put16(CELL(103), get16(CELL(103)) | 0x40);
    g_cpu.mem[LIFE(105)] = 0x33;
    uint16_t kept = get16(CELL(103)), kept5 = get16(CELL(105));
    uint8_t random = g_cpu.mem[PRNG + 4];
    const char *s = press(0);
    CHECKF(says(s, "Partly undone: Raise land, 8/10"), "%s", s);
    CHECK(get16(CELL(103)) == kept && get16(CELL(105)) == kept5 &&
          g_cpu.mem[LIFE(105)] == 0x33);
    CHECK(!memcmp(g_cpu.mem + CELL(100), g_start + CELL(100), 6));
    CHECK(get16(ENERGY) == 150);            /* not returned */
    CHECK(g_cpu.mem[COAST] == 1);           /* currents are due again */
    CHECK(g_cpu.mem[PRNG + 4] == random);   /* time has passed */
    CHECK(says(press(1), "Partly redone") && get16(ENERGY) == 150);
    CHECK(get16(CELL(103)) == kept);

    /* All of them: nothing is written and the entry goes. */
    for (int i = 100; i < 110; i++) g_cpu.mem[LIFE(i)] = 0x44;
    keep(g_edited);
    CHECK(says(press(0), "Cannot undo: the land has changed") && same(g_edited));
    CHECK(says(press(0), "Nothing to undo"));

    /* The sea rose over the old altitude, but not over the new one. */
    setup(1);
    int i = 11 - 2;                         /* altitude 11, land */
    stroke(ALTITUDE, i, 1);
    put16(SEA, 11);
    keep(g_edited);
    CHECK(says(press(0), "Cannot undo") && same(g_edited));
}

/* Time passed, but not over these cells. */
static void test_time_passed(void)
{
    setup(1);
    stroke(ALTITUDE, 200, 4);
    step();
    main_loop();
    put16(ENERGY, 20);                      /* most of it came back by itself */
    g_cpu.mem[COAST] = 0;
    CHECK(says(press(0), "Undone"));
    CHECK(get16(ENERGY) == 0 && get16(ENERGY + 2) == 0);
    CHECK(g_cpu.mem[COAST] == 1);
    CHECK(says(press(1), "Redone") && get16(ENERGY) == 50);
    CHECK(says(press(0), "Undone") && g_cpu.mem[COAST] == 1);

    /* A stroke in the middle of a step is never treated as exact. */
    setup(1);
    step();
    stroke(ALTITUDE, 200, 4);
    main_loop();
    CHECK(says(press(0), "Undone") && g_cpu.mem[COAST] == 1 &&
          g_cpu.mem[PRNG] != g_start[PRNG]);
}

static void test_energy(void)
{
    setup(1);
    stroke(PAINT, 11, 2);
    press(0);
    CHECK(get16(ENERGY) == 100);
    put16(ENERGY, 4980);
    keep(g_edited);
    CHECK(says(press(1), "Not enough energy") && same(g_edited));
    CHECK(map_undo_count(1) == 1);
    put16(ENERGY, 4950);
    CHECK(says(press(1), "Redone") && get16(ENERGY) == 5000);
    stroke(PAINT, 40, 2);                   /* the game refuses */
    CHECK(map_undo_count(0) == 1);

    setup(1);                               /* Experimental: no limit */
    put16(BUDGET, 0xFFFF);
    put16(BUDGET + 2, 0xFFFF);
    stroke(PAINT, 11, 2);
    CHECK(says(press(0), "Undone") && says(press(1), "Redone"));
    CHECK(get16(ENERGY) == 150);
}

/* With the Free energy assist (assist.h) a redo costs nothing. */
static void test_free_energy(void)
{
    setup(1);
    stroke(PAINT, 11, 2);                       /* paid for */
    CHECK(get16(ENERGY) == 150);
    CHECK(says(press(0), "Undone") && get16(ENERGY) == 100);
    assist_set(ASSIST_ENERGY, 1);
    put16(ENERGY, 0);                           /* as the assist leaves it */
    CHECK(says(press(1), "Redone") && get16(ENERGY) == 0);
    CHECK(says(press(0), "Undone") && get16(ENERGY) == 0);
    put16(BUDGET, 20);                          /* less than the stroke's cost */
    CHECK(says(press(1), "Redone") && get16(ENERGY) == 0);
    assist_all_off();
}

static void test_cleared(void)
{
    setup(1);
    stroke(PAINT, 11, 2);
    stroke_keys(DISASTER, 0, 0, 0, 2);      /* a disaster costs energy */
    CHECK(says(press(0), "Cannot undo placing"));
    stroke(PAINT, 13, 2);
    stroke_keys(DISASTER, 5, 1, 1, 2);      /* Shift: only looks */
    stroke_keys(DISASTER, 5, 1, 0, 8);      /* so does the right button */
    CHECK(map_undo_count(0) == 1);

    map_undo_planet_changed();
    CHECK(says(press(0), "another planet"));
    stroke(PAINT, 15, 2);
    put16(SCALE, 2);
    keep(g_edited);
    CHECK(says(press(0), "time scale") && same(g_edited));
    stroke(PAINT, 17, 2);
    put16(SCALE, 3);
    step();
    put16(SCALE, 2);                        /* and back: still gone */
    CHECK(says(press(0), "time scale"));

    /* No planet, and a game that does not get to its main loop. */
    put16(SCALE, 0);
    CHECK(says(press(0), "No planet"));
    put16(SCALE, 2);
    map_undo_request(0);
    guest_command_expire(g_now);
    CHECK(map_undo_take_notice() == NULL);
    guest_command_expire(g_now + 5000);
    CHECK(says(map_undo_take_notice(), "Not available"));
}

static void test_bounded(void)
{
    setup(1);
    for (int i = 0; i < MAP_UNDO_MAX + 5; i++) stroke(PAINT, 28 * i + 12, 1);
    CHECK(map_undo_count(0) == MAP_UNDO_MAX);
    for (int i = 0; i < MAP_UNDO_MAX; i++) CHECK(says(press(0), "Undone"));
    CHECK(says(press(0), "Nothing to undo"));
    for (int i = 0; i < 5; i++) CHECK(get16(CELL(28 * i + 12)) >> 5 == 5);
    CHECK(get16(CELL(28 * 5 + 12)) >> 5 == 3);
    setup(1);
    stroke(PAINT, 0, 8192);                 /* the whole planet */
    CHECK(says(press(0), "Undone") && get16(ENERGY) == 100);
    CHECK(!memcmp(g_cpu.mem + CELL(0), g_start + CELL(0), 16384));
}

int main(void)
{
    g_cpu.mem = (uint8_t *)calloc(MEM_SIZE, 1);
    g_start = (uint8_t *)calloc(MEM_SIZE, 1);
    g_edited = (uint8_t *)calloc(MEM_SIZE, 1);
    if (!g_cpu.mem || !g_start || !g_edited) return 2;
    test_exact();
    test_off();
    test_changed();
    test_time_passed();
    test_energy();
    test_free_energy();
    test_cleared();
    test_bounded();
    map_undo_reset();
    return ht_finish("map_undo_test");
}
