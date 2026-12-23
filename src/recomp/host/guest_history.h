/* Read-only copy of the game's own graph history (issue #52).
 *
 * The game keeps 18 rows of 32 scaled samples (history_sample_buffer) and maps
 * its 15 graph categories to rows (history_category_rows).  Only those 15 rows
 * are exposed.  history_sample_shift (fn_0D9A2) stores
 *     clamp(counter / divisor, 0, 239)
 * so a stored sample is a graph height, not the counter itself.  The rules here
 * follow that writer and the native History window, which plots sample
 * indexes 1..31 above history_sample_count.  See docs/SAVE_FORMAT.md.
 *
 * Nothing here writes guest memory or runs guest code.  Rows are updated one by
 * one during a simulation step, so call it between steps (docs/OVERLAY.md). */
#ifndef GUEST_HISTORY_H
#define GUEST_HISTORY_H

#include <stddef.h>
#include <stdint.h>

#define GUEST_HISTORY_POINTS 31         /* oldest first; the last is newest */
#define GUEST_HISTORY_MAX    0xEF       /* larger values are stored as this */
#define GUEST_OMEGA_NO_LIMIT 0xFFFFFFFFu /* GuestHistory.omega_budget */

/* The game's category order. */
typedef enum GuestHistoryId {
    GUEST_HISTORY_CO2 = 0,
    GUEST_HISTORY_O2,
    GUEST_HISTORY_CH4,
    GUEST_HISTORY_SEA_TEMPERATURE,
    GUEST_HISTORY_AIR_TEMPERATURE,
    GUEST_HISTORY_RAINFALL,
    GUEST_HISTORY_POPULATION,
    GUEST_HISTORY_BIOMASS,
    GUEST_HISTORY_DIVERSITY,
    GUEST_HISTORY_FOSSILS,
    GUEST_HISTORY_ATOMIC_FUEL,
    GUEST_HISTORY_FOOD,
    GUEST_HISTORY_WAR,
    GUEST_HISTORY_PLAGUE,
    GUEST_HISTORY_POLLUTION,
    GUEST_HISTORY_SERIES
} GuestHistoryId;

typedef struct GuestHistoryInfo {
    const char *name;           /* the game's label */
    const char *short_name;     /* at most 4 characters */
    uint8_t row;                /* expected history_category_rows entry */
    uint16_t divisor;           /* expected scale */
    /* The value handed to the writer is a known counter, so a stored sample can
     * be turned back into a range.  0 for the gases, which go through an
     * undecoded curve first, and for war, plague and pollution. */
    uint8_t counter_known;
} GuestHistoryInfo;

typedef struct GuestHistory {
    int planet_loaded;
    int first;                  /* first recorded point; POINTS = none yet */
    /* 0 when this kind of planet never samples the row: DaisyWorld records only
     * Air Temperature, BioMass and Diversity. */
    uint8_t recorded[GUEST_HISTORY_SERIES];
    /* 0 when not recorded, or when the row table or a sample is not what the
     * game writes. */
    uint8_t available[GUEST_HISTORY_SERIES];
    /* Counter units per stored unit, or 0 if no range can be given. */
    uint16_t divisor[GUEST_HISTORY_SERIES];
    uint8_t stored[GUEST_HISTORY_SERIES][GUEST_HISTORY_POINTS];
    /* Live counters, for series whose counter is part of a saved planet.  The
     * climate means are not saved, so after a load they would be stale. */
    uint8_t has_now[GUEST_HISTORY_SERIES];
    int32_t now[GUEST_HISTORY_SERIES];
    uint32_t omega_used, omega_budget;  /* chunks 95/96 */
} GuestHistory;

/* NULL if out of range. */
const GuestHistoryInfo *guest_history_info(int series);

/* Fill *out; returns planet_loaded.  NULL or short memory, or no planet, gives
 * an all-zero result with first == GUEST_HISTORY_POINTS. */
int guest_history_read(const uint8_t *mem, size_t mem_size, GuestHistory *out);
int guest_history_equal(const GuestHistory *a, const GuestHistory *b);

/* The counter values that produce this stored sample.  Returns 0 if unknown,
 * 1 for *lo..*hi, 2 when it sits at the limit and only *lo is meaningful. */
int guest_history_range(const GuestHistory *h, int series, int point,
                        int32_t *lo, int32_t *hi);

#endif