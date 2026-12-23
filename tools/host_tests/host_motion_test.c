/*
 * host_motion_test.c - reduced motion: the setting and what the system says.
 *
 * host-test-sources: src/recomp/host/host_motion.c
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L     /* setenv */
#endif
#include "host_test.h"
#include "recomp/host/host_motion.h"
#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#endif

static void env_set(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    if (*value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

int main(void)
{
    static const struct { const char *text; int reduced; } file[] = {
        { "", 0 },
        { "[Settings]\ngtk-enable-animations=0\n", 1 },
        { "[Settings]\r\n  gtk-enable-animations = false\r\n", 1 },
        { "[Settings]\ngtk-enable-animations=1\n", 0 },
        { "gtk-enable-animations=true", 0 },
        { "#gtk-enable-animations=0\n", 0 },
        { "gtk-enable-animations-x=0\n", 0 },
        { "gtk-enable-animations", 0 },
        { "[KDE]\nAnimationDurationFactor=0\n", 1 },
        { "[KDE]\nAnimationDurationFactor=0.0", 1 },
        { "[KDE]\nAnimationDurationFactor=0.5\n", 0 },
        { "[KDE]\nAnimationDurationFactor=1\n", 0 },
        { "[KDE]\nAnimationDurationFactor=\n", 0 },
    };
    for (size_t i = 0; i < sizeof file / sizeof file[0]; i++)
        CHECKF(host_motion_file_reduced(file[i].text) == file[i].reduced, "file %d",
               (int)i);

    /* A headless run does not ask the computer. */
    env_set("SIMEARTH_HEADLESS", "1");
    for (int still = 0; still < 2; still++) {
        env_set("SIMEARTH_UI_OS_MOTION", still ? "0" : "1");
        CHECK(host_motion_system_reduced() == still);
        CHECK(host_motion_reduced(HOST_MOTION_AUTO) == still);
        CHECK(host_motion_reduced(HOST_MOTION_REDUCE) == 1);
        CHECK(host_motion_reduced(HOST_MOTION_FULL) == 0);
    }

    /* The real question only has to come back with yes or no. */
    env_set("SIMEARTH_HEADLESS", "");
    int now = host_motion_system_reduced();
    CHECK(now == 0 || now == 1);
    return ht_finish("host_motion");
}
