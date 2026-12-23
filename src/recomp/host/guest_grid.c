/* Read-only decoder for SimEarth's planet grids; see guest_grid.h. */
#include "guest_grid.h"

#include "recomp_symbols.h"

#include <string.h>

/* Every address used here lies below the video window. */
#define GRID_MIN_MEM 0xA0000u

#define SCENARIO_MARS 9
#define SCENARIO_VENUS 10
#define SELECTOR_DAISYWORLD 5

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return (uint16_t)(m[at] | (m[at + 1] << 8));
}

static const uint32_t g_coarse[GUEST_COARSE_COUNT] = {
    SIMEARTH_SYM_PLANET_COARSE_GRID_4EC2_LINEAR,
    SIMEARTH_SYM_PLANET_COARSE_GRID_DF08_LINEAR,
    SIMEARTH_SYM_PLANET_COARSE_GRID_6EE1_LINEAR,
    SIMEARTH_SYM_PLANET_COARSE_GRID_B706_LINEAR,
    SIMEARTH_SYM_PLANET_COARSE_GRID_56C2_LINEAR,
    SIMEARTH_SYM_PLANET_COARSE_GRID_46C2_LINEAR,
    SIMEARTH_SYM_PLANET_COARSE_GRID_F4EB_LINEAR
};

static int grid_ok(const uint8_t *mem, size_t size, int x, int y)
{
    return mem && size >= GRID_MIN_MEM && x >= 0 && x < GUEST_GRID_W &&
           y >= 0 && y < GUEST_GRID_H_CELLS;
}

int guest_grid_primary(const uint8_t *mem, size_t size, int x, int y,
                       uint16_t *out)
{
    if (!grid_ok(mem, size, x, y)) return 0;
    *out = rd16(mem, SIMEARTH_SYM_PLANET_PRIMARY_CELL_GRID_LINEAR +
                     2u * (uint32_t)(x * GUEST_GRID_H_CELLS + y));
    return 1;
}

int guest_grid_life(const uint8_t *mem, size_t size, int x, int y,
                    uint8_t *out)
{
    if (!grid_ok(mem, size, x, y)) return 0;
    *out = mem[SIMEARTH_SYM_PLANET_CELL_BYTE_GRID_LINEAR +
               (uint32_t)(x * GUEST_GRID_H_CELLS + y)];
    return 1;
}

int guest_grid_coarse(const uint8_t *mem, size_t size, GuestCoarse layer,
                      int x, int y, uint8_t *out)
{
    if ((int)layer < 0 || layer >= GUEST_COARSE_COUNT ||
        !grid_ok(mem, size, x, y)) return 0;
    *out = mem[g_coarse[layer] +
               (uint32_t)((x >> 1) * (GUEST_GRID_H_CELLS / 2) + (y >> 1))];
    return 1;
}

int guest_grid_equal(const uint8_t *a, const uint8_t *b, size_t size)
{
    const uint32_t cells = GUEST_GRID_W * GUEST_GRID_H_CELLS;
    if (!a || !b || size < GRID_MIN_MEM) return 0;
#define SAME(at, bytes) (!memcmp(a + (at), b + (at), bytes))
    for (int i = 0; i < GUEST_COARSE_COUNT; i++)
        if (!SAME(g_coarse[i], cells / 4)) return 0;
    return SAME(SIMEARTH_SYM_PLANET_PRIMARY_CELL_GRID_LINEAR, 2 * cells) &&
           SAME(SIMEARTH_SYM_PLANET_CELL_BYTE_GRID_LINEAR, cells) &&
           SAME(SIMEARTH_SYM_SEA_LEVEL_WORD_LINEAR, 2);
#undef SAME
}

int guest_grid_cell(const uint8_t *mem, size_t size, int x, int y,
                    GuestCell *out)
{
    memset(out, 0, sizeof *out);
    if (!guest_grid_primary(mem, size, x, y, &out->primary)) return 0;
    guest_grid_life(mem, size, x, y, &out->life);
    for (int i = 0; i < GUEST_COARSE_COUNT; i++)
        guest_grid_coarse(mem, size, (GuestCoarse)i, x, y, &out->coarse[i]);
    out->x = x;
    out->y = y;
    out->elevation = out->primary & 0x1F;
    out->biome = (out->primary >> 5) & 7;
    out->civ = (out->primary >> 8) & 0x3F;
    out->inhabited = (out->primary & 0x4000) != 0;
    out->water = (out->primary & 0x8000) != 0;

    int sea = (int16_t)rd16(mem, SIMEARTH_SYM_SEA_LEVEL_WORD_LINEAR);
    int depth = sea - out->elevation;
    if (out->water)
        out->sea = depth < 3 ? GUEST_SURFACE_SHELF :
                   depth < 6 ? GUEST_SURFACE_OCEAN : GUEST_SURFACE_DEEP_SEA;
    /* Biome first, like the game's readout: frozen sea has the Arctic biome. */
    out->surface = out->biome ? GUEST_SURFACE_BIOME :
                   out->water ? out->sea : GUEST_SURFACE_BARE;
    out->meters = -depth * guest_grid_level_meters(
                      rd16(mem, SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR));
    out->daisies = rd16(mem, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR) ==
                   SELECTOR_DAISYWORLD;
    return 1;
}

int guest_grid_level_meters(uint16_t scenario_id)
{
    return scenario_id == SCENARIO_MARS ? 900 : 500;
}

int guest_grid_celsius(uint8_t value, uint16_t scenario_id)
{
    int c = ((int)value - 0x46) / 4;    /* rounds toward zero, like the game */
    if (scenario_id == SCENARIO_MARS) c -= 50;
    if (scenario_id == SCENARIO_VENUS) c += 200;
    return c;
}

size_t guest_grid_name(const uint8_t *mem, size_t size, GuestNames table,
                       int index, char out[GUEST_CELL_NAME_MAX])
{
    static const struct { uint32_t at; int count; } t[GUEST_NAMES_COUNT] = {
        { SIMEARTH_SYM_BIOME_NAME_TABLE_LINEAR, 8 },
        { SIMEARTH_SYM_LIFE_CLASS_NAME_TABLE_LINEAR, 16 },
        { SIMEARTH_SYM_TECH_LEVEL_NAME_TABLE_LINEAR, 8 },
        { SIMEARTH_SYM_MAP_EVENT_NAME_TABLE_LINEAR, 16 },
        { SIMEARTH_SYM_SAPIENT_SPECIES_NAME_TABLE_LINEAR, 16 },
        { SIMEARTH_SYM_TERRAFORMER_NAME_TABLE_LINEAR, 8 },
        { SIMEARTH_SYM_GRAPH_VIEW_TITLE_TABLE_LINEAR, 12 }
    };
    out[0] = '\0';
    if (!mem || size < GRID_MIN_MEM || (int)table < 0 ||
        table >= GUEST_NAMES_COUNT || index < 0 || index >= t[table].count)
        return 0;
    uint32_t slot = t[table].at + 4u * (uint32_t)index;
    uint32_t at = (uint32_t)rd16(mem, slot + 2) * 16u + rd16(mem, slot);
    if (at < 0x500 || at + GUEST_CELL_NAME_MAX > GRID_MIN_MEM) return 0;
    size_t n = 0;
    while (n < GUEST_CELL_NAME_MAX && mem[at + n]) {
        if (mem[at + n] < 0x20) return 0;
        n++;
    }
    if (n == GUEST_CELL_NAME_MAX) return 0;
    memcpy(out, mem + at, n);
    out[n] = '\0';
    return n;
}
