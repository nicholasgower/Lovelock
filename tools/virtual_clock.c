/* virtual_clock.c - see virtual_clock.h.  Test builds only. */
#define VIRTUAL_CLOCK_IMPL
#include "virtual_clock.h"
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VC_STEP_US 5ULL            /* per clock read */
#define VC_BASE_US 1000000ULL      /* the runtime treats time 0 as "unset" */
#define VC_BIOS_US 25000ULL        /* same period as tick_thread in main.c */
#define VC_START 654782400L        /* 1990-10-01, for DOS date and time */

static _Thread_local int t_main;
static int g_started;
static unsigned long long g_now = VC_BASE_US, g_next_bios, g_limit;

static void finish(void)
{
    static CPU cpu;
    cpu.mem = calloc(1, MEM_SIZE);   /* unused by the planar EGA renderer */
    video_snapshot(&cpu, "work/timeout.bmp");
    fprintf(stderr, "[vclock] finished at %llu us\n", g_now - VC_BASE_US);
    fflush(stderr);
    fflush(stdout);
    _exit(3);
}

static void advance(unsigned long long us)
{
    if (!g_started) {
        const char *s = getenv("SIMEARTH_WATCHDOG");
        g_started = t_main = 1;
        g_limit = VC_BASE_US + (s ? strtoull(s, NULL, 10) : 0) * 1000000ULL;
    }
    if (!t_main) return;
    g_now += us;
    if (g_now >= g_next_bios) {
        g_next_bios = g_now + VC_BIOS_US;
        runtime_set_bda_ticks(NULL, (unsigned long)
            ((g_now - VC_BASE_US) / 1000ULL * 1193ULL / 65536ULL));
    }
    if (g_limit > VC_BASE_US && g_now >= g_limit) {
        g_limit = 0;
        finish();
    }
}

unsigned long long vc_read_us(void)
{
    advance(VC_STEP_US);
    return g_now;
}

void vc_sleep_us(unsigned long long us)
{
    if (g_started && !t_main) {
#ifdef _WIN32
        Sleep((DWORD)(us / 1000ULL));
#else
        usleep((useconds_t)us);
#endif
        return;
    }
    advance(us);
}

time_t vc_time(time_t *out)
{
    time_t t = (time_t)(VC_START + (long)((g_now - VC_BASE_US) / 1000000ULL));
    if (out) *out = t;
    return t;
}

int vc_skip_thread(const char *name)
{
    return !strcmp(name, "tick_thread") || !strcmp(name, "watchdog_thread");
}
