/* map_undo.c - undo and redo for land edits.  See map_undo.h and
 * docs/MAP_UNDO.md, which has the evidence for every address here. */
#include "map_undo.h"

#include "../runtime16.h"
#include "assist.h"
#include "guest_command.h"
#include "host_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DGROUP          0x51690u
#define PLANET          0x3B2D0u
#define A_PRIMARY       (PLANET + 0x06BDu)  /* planet_primary_cell_grid */
#define A_LIFE          (PLANET + 0xBF08u)  /* planet_cell_byte_grid */
#define A_EVENTS        (PLANET + 0xB706u)  /* coarse layer, chunk 6 */
#define A_COAST_DIRTY   (PLANET + 0xB6E3u)  /* terrain_layer_dirty_flag */
#define A_PRNG          (DGROUP + 0x0AB4u)  /* prng_state */
#define A_TIMESCALE     (DGROUP + 0x0ABEu)  /* scenario_selector_word */
#define A_SEA           (DGROUP + 0x0ACEu)  /* sea_level_word */
#define A_ENERGY        (DGROUP + 0x0D00u)  /* omega_energy_used */
#define A_BUDGET        (DGROUP + 0x0D04u)  /* omega_energy_budget */
#define A_TOOL_ITEM     (DGROUP + 0x0D1Au)  /* edit_tool_icon_word */
#define A_TOOL          (DGROUP + 0x138Cu)  /* edit_tool_word */
#define A_UNSAVED       (DGROUP + 0x138Eu)  /* world_dirty_flag */

#define CELLS 8192
#define EVENTS 2048
#define PRNG_SIZE 10
#define ALTITUDE 0x1Fu

/* edit_tool_word */
#define TOOL_ALTITUDE 5
#define TOOL_BIOME 8
#define TOOL_EXAMINE 9

#define EDIT_SEG 0x2E55u        /* edit_tool_stroke */
#define EDIT_OFF 0x027Bu
#define EDIT_REDRAW_SEG 0x054Bu /* edit_window_redraw */
#define EDIT_REDRAW_OFF 0x0395u
#define MAP_REDRAW_SEG 0x0862u  /* map_window_redraw */
#define MAP_REDRAW_OFF 0x1975u

#define WAIT_MS 2000ul

typedef struct Cell {
    uint16_t at, before, after;             /* index, primary word */
    uint8_t life_before, life_after;
} Cell;

typedef enum Kind { PAINT, RAISE, LOWER } Kind;

typedef struct Edit {
    Cell *cell;
    int n;
    Kind kind;
    int32_t cost;               /* energy the stroke took */
    int refunded;               /* undo gave it back */
    uint8_t prng_before[PRNG_SIZE], prng_after[PRNG_SIZE];
    uint8_t coast_before;
    uint16_t sea;               /* sea level the cells' water bits belong to */
    uint32_t step;              /* simulation steps begun before it */
    int exact;                  /* nothing else ran around it so far */
} Edit;

typedef enum Why { WHY_NONE = 0, WHY_PLANET, WHY_TIMESCALE, WHY_TOOL, WHY_MEMORY } Why;

static struct {
    int on, running;
    Edit edit[MAP_UNDO_MAX];
    int count, pos;             /* edits below pos are done, the rest undone */
    Why why;                    /* why the history is empty */
    uint16_t timescale;
    uint32_t step;
    int in_step;                /* a simulation step may be unfinished */
    GuestCmdTicket ticket[4];   /* shortcuts not settled yet */
    char notice[200];
    /* The grids before the running stroke. */
    uint8_t primary[CELLS * 2], life[CELLS], events[EVENTS];
} g;

static const int g_dir[2] = { 0, 1 };       /* undo, redo */

static uint16_t rd16(const CPU *cpu, uint32_t a)
{
    return (uint16_t)(cpu->mem[a] | cpu->mem[a + 1] << 8);
}

static void wr16(CPU *cpu, uint32_t a, uint16_t v)
{
    cpu->mem[a] = (uint8_t)v;
    cpu->mem[a + 1] = (uint8_t)(v >> 8);
}

static int32_t rd32(const CPU *cpu, uint32_t a)
{
    return (int32_t)(rd16(cpu, a) | (uint32_t)rd16(cpu, a + 2) << 16);
}

static void wr32(CPU *cpu, uint32_t a, int32_t v)
{
    wr16(cpu, a, (uint16_t)v);
    wr16(cpu, a + 2, (uint16_t)((uint32_t)v >> 16));
}

/* ---- history ------------------------------------------------------------ */

static void drop(int i)
{
    free(g.edit[i].cell);
    memmove(&g.edit[i], &g.edit[i + 1],
            (size_t)(g.count - i - 1) * sizeof g.edit[0]);
    g.count--;
    if (i < g.pos) g.pos--;
}

static void forget(Why why)
{
    if (!g.count && why != WHY_TOOL && why != WHY_MEMORY) {
        g.why = WHY_NONE;       /* there was nothing to lose */
        return;
    }
    if (trace_enabled())
        trace_log("[HOST] map undo cleared n=%d why=%d\n", g.count, (int)why);
    while (g.count) drop(g.count - 1);
    g.why = why;
}

/* A new time scale rewrites the map and the rules for it. */
static void check_timescale(const CPU *cpu)
{
    uint16_t now = rd16(cpu, A_TIMESCALE);
    if (now == g.timescale) return;
    if (g.count) forget(WHY_TIMESCALE);
    g.timescale = now;
}

static void add(const Edit *e)
{
    while (g.count > g.pos) drop(g.count - 1);      /* a new edit ends redo */
    if (g.count == MAP_UNDO_MAX) drop(0);
    g.edit[g.count++] = *e;
    g.pos = g.count;
    g.why = WHY_NONE;
}

/* ---- recording ---------------------------------------------------------- */

static void main_loop(CPU *cpu)
{
    (void)cpu;
    g.in_step = 0;
}

static int cell_changed(const CPU *cpu, int i)
{
    return memcmp(g.primary + i * 2, cpu->mem + A_PRIMARY + i * 2, 2) != 0 ||
           g.life[i] != cpu->mem[A_LIFE + i];
}

static void record(CPU *cpu, Edit *e)
{
    int n = 0;
    for (int i = 0; i < CELLS; i++) n += cell_changed(cpu, i);
    e->cost = rd32(cpu, A_ENERGY) - e->cost;
    if (!n && !e->cost) return;                     /* refused */
    e->cell = (Cell *)malloc((size_t)(n ? n : 1) * sizeof *e->cell);
    if (!e->cell) {
        forget(WHY_MEMORY);
        return;
    }
    for (int i = 0; i < CELLS; i++) {
        if (!cell_changed(cpu, i)) continue;
        Cell *c = &e->cell[e->n++];
        c->at = (uint16_t)i;
        c->before = (uint16_t)(g.primary[i * 2] | g.primary[i * 2 + 1] << 8);
        c->after = rd16(cpu, A_PRIMARY + (uint32_t)i * 2);
        c->life_before = g.life[i];
        c->life_after = cpu->mem[A_LIFE + i];
    }
    memcpy(e->prng_after, cpu->mem + A_PRNG, PRNG_SIZE);
    add(e);
    if (trace_enabled())
        trace_log("[HOST] map edit recorded kind=%d cells=%d cost=%ld exact=%d n=%d\n",
                  (int)e->kind, e->n, (long)e->cost, e->exact, g.count);
}

/* Run edit_tool_stroke here, to see the planet before and after it. */
static int stroke(CPU *cpu)
{
    uint16_t scale = rd16(cpu, A_TIMESCALE);
    if (g.running || scale < 1 || scale > 6) return 0;
    check_timescale(cpu);

    uint16_t tool = rd16(cpu, A_TOOL);
    uint32_t event = ((uint32_t)mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 6)) << 4) +
                     mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
    /* Shift or the right button only looks at a cell, whatever the tool. */
    int look = tool == TOOL_EXAMINE || (cpu->mem[event + 2] & 3) ||
               (cpu->mem[event + 7] & 8);
    if (look) return 0;

    Edit e;
    memset(&e, 0, sizeof e);
    e.kind = tool == TOOL_BIOME ? PAINT :
             rd16(cpu, A_TOOL_ITEM) == 0x8F ? LOWER : RAISE;
    e.cost = rd32(cpu, A_ENERGY);
    e.coast_before = cpu->mem[A_COAST_DIRTY];
    e.sea = rd16(cpu, A_SEA);
    e.step = g.step;
    e.exact = !g.in_step;
    memcpy(e.prng_before, cpu->mem + A_PRNG, PRNG_SIZE);
    memcpy(g.primary, cpu->mem + A_PRIMARY, sizeof g.primary);
    memcpy(g.life, cpu->mem + A_LIFE, sizeof g.life);
    memcpy(g.events, cpu->mem + A_EVENTS, sizeof g.events);

    g.running = 1;
    int ran = recomp_dispatch(cpu, EDIT_SEG, EDIT_OFF);
    if (ran) recomp_run_tail(cpu);
    g.running = 0;
    if (!ran) return 0;         /* the caller runs it, unrecorded */

    if (!g.on || cpu->halted) return 1;
    if (tool == TOOL_BIOME || tool == TOOL_ALTITUDE) {
        record(cpu, &e);
    } else if (rd32(cpu, A_ENERGY) != e.cost ||
               memcmp(g.primary, cpu->mem + A_PRIMARY, sizeof g.primary) ||
               memcmp(g.life, cpu->mem + A_LIFE, sizeof g.life) ||
               memcmp(g.events, cpu->mem + A_EVENTS, sizeof g.events)) {
        /* Otherwise the next undo would skip what the player did last. */
        forget(WHY_TOOL);
    }
    return 1;
}

int map_undo_guest_enter(CPU *cpu, const char *fn)
{
    if (!g.on) return 0;
    if (!strcmp(fn, "fn_0D93F")) {                  /* sim_step */
        g.step++;
        g.in_step = 1;
        check_timescale(cpu);
        return 0;
    }
    return !strcmp(fn, "ovl26_2E7CB") && stroke(cpu);
}

void map_undo_planet_changed(void)
{
    if (g.on) forget(WHY_PLANET);
}

/* ---- undo and redo ------------------------------------------------------ */

static void say(const char *text)
{
    snprintf(g.notice, sizeof g.notice, "%s", text);
}

static const char *nothing(int redo)
{
    if (redo) return host_text("undo.no_redo", "Nothing to redo");
    switch (g.why) {
        case WHY_PLANET:
            return host_text("undo.planet",
                             "Nothing to undo: this is another planet");
        case WHY_TIMESCALE:
            return host_text("undo.timescale",
                             "Nothing to undo: the time scale has changed");
        case WHY_TOOL:
            return host_text("undo.tool", "Cannot undo placing, moving or events");
        case WHY_MEMORY:
            return host_text("undo.memory", "Cannot undo: out of memory");
        case WHY_NONE: break;
    }
    return host_text("undo.none", "Nothing to undo");
}

/* May this cell be written?  Only if it still is what the edit or the undo left,
 * and the sea has not moved past the altitude that goes back. */
static int restorable(const CPU *cpu, const Edit *e, const Cell *c, int redo)
{
    unsigned alt = (redo ? c->after : c->before) & ALTITUDE;
    return rd16(cpu, A_PRIMARY + (uint32_t)c->at * 2) ==
               (redo ? c->before : c->after) &&
           cpu->mem[A_LIFE + c->at] == (redo ? c->life_before : c->life_after) &&
           (alt <= e->sea) == (alt <= rd16(cpu, A_SEA));
}

static void far_call(CPU *cpu, uint16_t seg, uint16_t off)
{
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    recomp_dispatch(cpu, seg, off);
    recomp_run_tail(cpu);
}

static void announce(const Edit *e, int redo, int done)
{
    const char *what =
        e->kind == PAINT ? host_text("undo.paint", "Paint land") :
        e->kind == RAISE ? host_text("undo.raise", "Raise land") :
                           host_text("undo.lower", "Lower land");
    if (done == e->n)
        snprintf(g.notice, sizeof g.notice, "%s: %s",
                 redo ? host_text("undo.redone", "Redone")
                      : host_text("undo.undone", "Undone"), what);
    else
        snprintf(g.notice, sizeof g.notice, "%s: %s, %d/%d. %s",
                 redo ? host_text("undo.part_redone", "Partly redone")
                      : host_text("undo.part_undone", "Partly undone"),
                 what, done, e->n,
                 host_text("undo.kept", "The other cells have changed since."));
}

/* Runs at the safe point of guest_command.h. */
static int apply(void *user, CPU *cpu)
{
    int redo = *(const int *)user;
    if (!g.on) return 1;
    check_timescale(cpu);
    int i = redo ? g.pos : g.pos - 1;
    if (i < 0 || i >= g.count) {
        say(nothing(redo));
        return 1;
    }
    Edit *e = &g.edit[i];
    int32_t used = rd32(cpu, A_ENERGY), budget = rd32(cpu, A_BUDGET);
    int free_energy = assist_get(ASSIST_ENERGY);
    /* The game's own test, omega_energy_spend. */
    if (!free_energy && redo && e->refunded && budget >= used && budget < used + e->cost) {
        say(host_text("undo.energy", "Not enough energy to redo"));
        return 1;
    }

    int done = 0, altitude = 0;
    for (int k = 0; k < e->n; k++) {
        const Cell *c = &e->cell[k];
        if (!restorable(cpu, e, c, redo)) continue;
        wr16(cpu, A_PRIMARY + (uint32_t)c->at * 2, redo ? c->after : c->before);
        cpu->mem[A_LIFE + c->at] = redo ? c->life_after : c->life_before;
        altitude |= (c->before ^ c->after) & ALTITUDE;
        done++;
    }
    if (trace_enabled())
        trace_log("[HOST] map %s cells=%d of %d\n", redo ? "redo" : "undo", done, e->n);
    if (e->n && !done) {
        drop(i);
        say(redo ? host_text("undo.changed_redo",
                             "Cannot redo: the land has changed since")
                 : host_text("undo.changed", "Cannot undo: the land has changed since"));
        return 1;
    }

    if (e->step != g.step || done != e->n || rd16(cpu, A_SEA) != e->sea) e->exact = 0;
    if (altitude)               /* have the ocean currents rebuilt */
        cpu->mem[A_COAST_DIRTY] = !redo && e->exact ? e->coast_before : 1;
    if (e->exact &&
        !memcmp(cpu->mem + A_PRNG, redo ? e->prng_before : e->prng_after, PRNG_SIZE))
        memcpy(cpu->mem + A_PRNG, redo ? e->prng_after : e->prng_before, PRNG_SIZE);
    if (redo ? e->refunded : done == e->n) {
        used += redo ? e->cost : -e->cost;
        /* Some came back by itself.  The assist gives everything back, but only
         * where the game charges for something, which is not here. */
        wr32(cpu, A_ENERGY, used < 0 || free_energy ? 0 : used);
        e->refunded = !redo;
    }
    cpu->mem[A_UNSAVED] = 1;
    g.pos += redo ? 1 : -1;
    announce(e, redo, done);
    far_call(cpu, EDIT_REDRAW_SEG, EDIT_REDRAW_OFF);
    far_call(cpu, MAP_REDRAW_SEG, MAP_REDRAW_OFF);
    return 0;
}

void map_undo_request(int redo)
{
    if (!g.on) {
        say(host_text("undo.off", "Undo is off (settings, Enhancements)"));
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (g.ticket[i]) continue;
        g.ticket[i] = guest_command_submit_call(apply, (void *)&g_dir[redo != 0],
                                                GUEST_CMD_NEEDS_PLANET, WAIT_MS);
        if (g.ticket[i]) return;
        break;
    }
    say(host_text("osd.busy", "Not available right now"));
}

const char *map_undo_take_notice(void)
{
    static char out[sizeof g.notice];
    for (int i = 0; i < 4; i++) {
        GuestCmdReason why;
        if (!g.ticket[i]) continue;
        GuestCmdState s = guest_command_state(g.ticket[i], &why);
        if (s == GUEST_CMD_REJECTED)
            say(why == GUEST_CMD_NO_PLANET
                    ? host_text("osd.no_planet", "No planet is loaded")
                    : host_text("osd.busy", "Not available right now"));
        if (s == GUEST_CMD_REJECTED || s == GUEST_CMD_FINISHED ||
            s == GUEST_CMD_UNKNOWN) g.ticket[i] = 0;
    }
    if (!g.notice[0]) return NULL;
    memcpy(out, g.notice, sizeof out);
    g.notice[0] = '\0';
    return out;
}

/* ---- setting ------------------------------------------------------------ */

void map_undo_enable(int on)
{
    on = on != 0;
    if (on == g.on) return;
    while (g.count) drop(g.count - 1);
    g.on = on;
    g.why = WHY_NONE;
    g.in_step = 1;              /* unknown until the main loop comes by */
    g.timescale = 0;
    runtime_set_main_loop_hook(main_loop, on);
}

int map_undo_count(int redo) { return redo ? g.count - g.pos : g.pos; }

void map_undo_reset(void)
{
    map_undo_enable(0);
    memset(&g, 0, sizeof g);
}
