/* pla_file_check.c - print what src/recomp/host/pla_file.c sees in each file.
 * Built and compared with tools/save_format.py by tools/save_atomic_test.py. */
#include "recomp/host/pla_file.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        PlaMeta m;
        unsigned errors = pla_file_check(argv[i], &m);
        printf("%u|%s|%lu|%lu|%u|%u|%u|%u\n", errors, m.name,
               (unsigned long)m.clock_age, (unsigned long)m.clock_fraction,
               m.clock_digit, m.scenario_id, m.new_planet_mode, m.scene_selector);
    }
    return 0;
}
