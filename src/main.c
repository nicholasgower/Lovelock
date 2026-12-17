/*
 * SimEarthRecomp - host entry point (scaffold)
 *
 * Goal: statically recompile the DOS release of SimEarth (1990, Maxis) with
 * the pcrecomp toolchain and run the lifted 16-bit code against the
 * runtime/recomp16 DOS HAL (vendored under src/recomp/).
 *
 * Nothing is wired up yet:
 *   - load SIMEARTH.EXE into the 1 MB guest address space (with relocations),
 *   - trace the MZ entry point / Microsoft C startup to find main(),
 *   - init the DOS HAL (src/recomp/dos_compat.c, hal/, platform/) and call
 *     the lifted game code generated into src/recomp/gen/.
 *
 * See README.md and docs/RECON.md for the current state of the project.
 */

#include "recomp/cpu.h"
#include "recomp/dos_compat.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    printf("[SimEarthRecomp] runtime scaffold only - see README.md and docs/RECON.md\n");
    return 0;
}
