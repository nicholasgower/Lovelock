/* guest_assist.c - see guest_assist.h. */
#include "guest_assist.h"

#include "../runtime16.h"
#include "assist.h"
#include "guest_command.h"
#include "recomp_symbols.h"

#include <string.h>

/* Of the random disasters, the "Fewer" setting lets one in this many happen. */
#define FEWER_KEEP 4u

/* Event types of map_event_start that count as disasters: Hurricane, Tidal Wave,
 * Meteor, Volcano, Forest Fire, Earthquake, Oil Spill, Plague and Pollution.
 * Atomic Bomb (4) and Battle (7) belong to a war and City Lift (10) to the exodus,
 * which the game also tracks elsewhere, so those always run. */
#define DISASTER_TYPES ((1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 5) | \
                        (1u << 6) | (1u << 9) | (1u << 11) | (1u << 12))

/* map_event_start(row, column, type) is about to run.  Its caller's segment tells
 * who wants the event: the tools are in MAP.OVL, and an event that is already
 * running, which also moves and spreads through here, is in the same segment.
 * Everything else is a random roll of the simulation. */
static int skip_disaster(CPU *cpu)
{
    static unsigned rolls;
    int mode = assist_get(ASSIST_DISASTERS);
    if (mode == ASSIST_DISASTERS_NORMAL) return 0;
    uint16_t ip = mem_read16(cpu, cpu->ss, cpu->sp);
    uint16_t from = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 2));
    uint16_t type = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 8));
    if (from == SIMEARTH_SYM_OMEGA_ENERGY_SPEND_SEGMENT ||
        from == SIMEARTH_SYM_MAP_EVENT_START_SEGMENT) return 0;
    if (type > 15 || !(DISASTER_TYPES >> type & 1u)) return 0;
    if (ip != 0xFFFF && ip != 0) return 0;      /* not a plain call */
    int keep = mode == ASSIST_DISASTERS_FEWER && ++rolls % FEWER_KEEP == 0;
    if (trace_enabled())
        trace_log("[ASSIST] event type=%u from=%04X %s\n", type, from,
                  keep ? "kept" : "skipped");
    if (keep) return 0;
    cpu->sp = (uint16_t)(cpu->sp + 4);          /* retf; the caller drops the rest */
    return 1;
}

/* omega_readout_refresh runs after every accepted cost and after every step, just
 * before the energy is drawn.  Giving everything back here is the state that the
 * game reaches by itself after a while; the budget is left alone. */
static void refund_energy(CPU *cpu)
{
    uint16_t seg = SIMEARTH_SYM_OMEGA_ENERGY_USED_SEGMENT;
    uint16_t off = SIMEARTH_SYM_OMEGA_ENERGY_USED_OFFSET;
    uint32_t used = mem_read16(cpu, seg, off) |
                    (uint32_t)mem_read16(cpu, seg, (uint16_t)(off + 2)) << 16;
    if (!used) return;
    mem_write16(cpu, seg, off, 0);
    mem_write16(cpu, seg, (uint16_t)(off + 2), 0);
    if (trace_enabled()) trace_log("[ASSIST] energy refunded=%u\n", (unsigned)used);
}

int guest_assist_enter(CPU *cpu, const char *fn)
{
    if (!assist_active()) return 0;
    if (!strcmp(fn, "fn_00F08")) return skip_disaster(cpu);
    if (assist_get(ASSIST_ENERGY) && !strcmp(fn, "fn_055DD")) refund_energy(cpu);
    return 0;
}

static int refresh_call(void *user, CPU *cpu)
{
    (void)user;
    push16(cpu, SIMEARTH_SYM_OMEGA_READOUT_REFRESH_SEGMENT);
    push16(cpu, 0xFFFF);
    recomp_dispatch(cpu, SIMEARTH_SYM_OMEGA_READOUT_REFRESH_SEGMENT,
                    SIMEARTH_SYM_OMEGA_READOUT_REFRESH_OFFSET);
    recomp_run_tail(cpu);
    return 0;
}

void guest_assist_refresh(void)
{
    guest_command_submit_call(refresh_call, NULL, GUEST_CMD_NEEDS_PLANET, 0);
}
