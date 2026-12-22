/* Read-only copy of the game's graph history; see guest_history.h. */
#include "guest_history.h"
#include "guest_state.h"

#include "recomp_symbols.h"

#include <string.h>

#define ROWS  18
#define WORDS 32        /* index 0 is shifted through but never plotted */

typedef char history_size_matches_catalog[
    SIMEARTH_SYM_HISTORY_SAMPLE_BUFFER_SIZE == ROWS * WORDS * 2 &&
    SIMEARTH_SYM_HISTORY_CATEGORY_ROWS_SIZE == GUEST_HISTORY_SERIES * 2 &&
    GUEST_HISTORY_POINTS == WORDS - 1 ? 1 : -1];

/* DGROUP:1D5C multipliers and DGROUP:1D80 divisors, one word per row, used by
 * history_sample_shift; they follow the category table at DGROUP:1D34. */
#define SCALE_MUL (SIMEARTH_SYM_HISTORY_CATEGORY_ROWS_LINEAR + 0x28u)
#define SCALE_DIV (SIMEARTH_SYM_HISTORY_CATEGORY_ROWS_LINEAR + 0x4Cu)

/* All fields lie in conventional memory below the video window. */
#define MIN_MEM 0xA0000u

static const GuestHistoryInfo g_info[GUEST_HISTORY_SERIES] = {
    { "CO2",             "CO2",  15, 500, 0 },
    { "O2",              "O2",   16, 500, 0 },
    { "CH4",             "CH4",  17, 500, 0 },
    { "Sea Temperature", "Sea",   4,   1, 1 },
    { "Air Temperature", "Air",   6,   1, 1 },
    { "Rainfall",        "Rain",  7,   1, 1 },
    { "Population",      "Pop",   9,  10, 1 },
    { "BioMass",         "Bio",  10, 120, 1 },
    { "Diversity",       "Div",  11,  12, 1 },
    { "Fossils",         "Foss", 12, 500, 1 },
    { "Atomic fuel",     "Atom", 13, 500, 1 },
    { "Food",            "Food", 14, 100, 1 },
    { "War",             "War",   1,   1, 0 },
    { "Plague",          "Plag",  2,   1, 0 },
    { "Pollution",       "Poll",  3,   1, 0 },
};

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return (uint16_t)(m[at] | (m[at + 1] << 8));
}

static uint32_t rd32(const uint8_t *m, uint32_t at)
{
    return (uint32_t)rd16(m, at) | ((uint32_t)rd16(m, at + 2) << 16);
}

const GuestHistoryInfo *guest_history_info(int series)
{
    return series >= 0 && series < GUEST_HISTORY_SERIES ? &g_info[series] : NULL;
}

/* DaisyWorld's step has its own writer (daisyworld_temperature_update) for rows
 * 6, 10 and 11.  Every other step uses planet_history_update, which always
 * writes all 15. */
static int is_recorded(unsigned selector, int s)
{
    return selector != GUEST_TIMESCALE_DAISYWORLD ||
           s == GUEST_HISTORY_AIR_TEMPERATURE || s == GUEST_HISTORY_BIOMASS ||
           s == GUEST_HISTORY_DIVERSITY;
}

static void read_series(const uint8_t *mem, int s, GuestHistory *out)
{
    const GuestHistoryInfo *in = &g_info[s];
    unsigned row = rd16(mem, SIMEARTH_SYM_HISTORY_CATEGORY_ROWS_LINEAR +
                             (uint32_t)s * 2);
    if (row != in->row) return;         /* also keeps row below ROWS */
    uint32_t at = SIMEARTH_SYM_HISTORY_SAMPLE_BUFFER_LINEAR + row * WORDS * 2 + 2;
    for (int i = out->first; i < GUEST_HISTORY_POINTS; i++) {
        unsigned v = rd16(mem, at + (uint32_t)i * 2);
        if (v > GUEST_HISTORY_MAX) {
            memset(out->stored[s], 0, sizeof out->stored[s]);
            return;
        }
        out->stored[s][i] = (uint8_t)v;
    }
    out->available[s] = 1;
    if (in->counter_known && rd16(mem, SCALE_MUL + row * 2) == 1 &&
        rd16(mem, SCALE_DIV + row * 2) == in->divisor)
        out->divisor[s] = in->divisor;
}

int guest_history_read(const uint8_t *mem, size_t mem_size, GuestHistory *out)
{
    static const struct { uint8_t series; uint32_t at; } now[] = {
        { GUEST_HISTORY_POPULATION, SIMEARTH_SYM_POPULATION_COUNTER_LINEAR },
        { GUEST_HISTORY_BIOMASS, SIMEARTH_SYM_BIOMASS_COUNTER_LINEAR },
        { GUEST_HISTORY_FOSSILS, SIMEARTH_SYM_FOSSILS_COUNTER_LINEAR },
        { GUEST_HISTORY_ATOMIC_FUEL, SIMEARTH_SYM_ATOMIC_FUEL_COUNTER_LINEAR },
        { GUEST_HISTORY_FOOD, SIMEARTH_SYM_FOOD_COUNTER_LINEAR },
    };
    memset(out, 0, sizeof *out);
    out->first = GUEST_HISTORY_POINTS;
    if (!mem || mem_size < MIN_MEM) return 0;
    unsigned selector = rd16(mem, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR);
    out->planet_loaded = selector >= GUEST_TIMESCALE_GEOLOGIC &&
                         selector <= GUEST_TIMESCALE_TERRAFORM;
    if (!out->planet_loaded) return 0;

    /* Counts down from 31 and keeps going below 0.  The native graph compares
     * it as a signed word and plots index i (1..31) when count < i. */
    int count = (int16_t)rd16(mem, SIMEARTH_SYM_HISTORY_SAMPLE_COUNT_LINEAR);
    out->first = count < 0 ? 0
               : count > GUEST_HISTORY_POINTS ? GUEST_HISTORY_POINTS : count;
    for (int s = 0; s < GUEST_HISTORY_SERIES; s++) {
        out->recorded[s] = (uint8_t)is_recorded(selector, s);
        if (out->recorded[s]) read_series(mem, s, out);
    }
    for (size_t i = 0; i < sizeof now / sizeof now[0]; i++) {
        if (!out->recorded[now[i].series]) continue;
        out->has_now[now[i].series] = 1;
        out->now[now[i].series] = (int32_t)rd32(mem, now[i].at);
    }
    out->omega_used = rd32(mem, SIMEARTH_SYM_OMEGA_ENERGY_USED_LINEAR);
    out->omega_budget = rd32(mem, SIMEARTH_SYM_OMEGA_ENERGY_BUDGET_LINEAR);
    return 1;
}

int guest_history_equal(const GuestHistory *a, const GuestHistory *b)
{
    return a->planet_loaded == b->planet_loaded && a->first == b->first &&
           a->omega_used == b->omega_used && a->omega_budget == b->omega_budget &&
           !memcmp(a->recorded, b->recorded, sizeof a->recorded) &&
           !memcmp(a->available, b->available, sizeof a->available) &&
           !memcmp(a->divisor, b->divisor, sizeof a->divisor) &&
           !memcmp(a->stored, b->stored, sizeof a->stored) &&
           !memcmp(a->has_now, b->has_now, sizeof a->has_now) &&
           !memcmp(a->now, b->now, sizeof a->now);
}

int guest_history_range(const GuestHistory *h, int series, int point,
                        int32_t *lo, int32_t *hi)
{
    if (series < 0 || series >= GUEST_HISTORY_SERIES || point < h->first ||
        point >= GUEST_HISTORY_POINTS || !h->available[series] ||
        !h->divisor[series]) return 0;
    int v = h->stored[series][point], d = h->divisor[series];
    *lo = v * d;
    *hi = v * d + d - 1;
    return v == GUEST_HISTORY_MAX ? 2 : 1;
}