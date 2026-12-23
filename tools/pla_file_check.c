/* pla_file_check.c - print what src/recomp/host/pla_file.c sees in each file.
 * Built and compared with tools/save_format.py by tools/save_atomic_test.py. */
#include "recomp/host/pla_file.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        PlaMeta m;
        unsigned errors = pla_file_check(argv[i], &m);
        printf("%u|%s|%lu|%lu|%u|%u|%u|%u", errors, m.name,
               (unsigned long)m.clock_age, (unsigned long)m.clock_fraction,
               m.clock_digit, m.scenario_id, m.new_planet_mode, m.scene_selector);
        printf("|%u|%u|%u|%u", m.earth_scenario, (unsigned)(uint16_t)m.step_count,
               m.mean_elevation, m.sea_level);
        printf("|%lu|%lu|%lu|%lu|%lu|%lu|%lu|%lu|%u\n",
               (unsigned long)m.fossils, (unsigned long)m.atomic_fuel,
               (unsigned long)m.food, (unsigned long)m.population,
               (unsigned long)m.land_cells, (unsigned long)m.biomass,
               (unsigned long)m.omega_spent, (unsigned long)m.omega_limit,
               (unsigned)(uint16_t)m.history_count);
    }
    return 0;
}
