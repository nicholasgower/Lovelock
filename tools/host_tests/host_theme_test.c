/*
 * host_theme_test.c - which look the settings and the system choose.
 *
 * host-test-sources: src/recomp/host/host_theme.c src/recomp/host/host_widgets.c
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L         /* setenv */
#endif
#include "host_test.h"
#include "recomp/host/host_theme.h"

static void set(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

int main(void)
{
    for (int c = 0; c < 3; c++)
        for (int t = 0; t < 3; t++)
            for (unsigned s = 0; s < 4; s++) {
                int high = c == HOST_LOOK_STRONG || (c == HOST_LOOK_AUTO && (s & 1));
                int large = t == HOST_LOOK_STRONG || (t == HOST_LOOK_AUTO && (s & 2));
                CHECKF(host_theme_for((HostLook)c, (HostLook)t, s) == hw_theme(high, large),
                       "contrast %d, text %d, system %u", c, t, s);
            }
    set("SIMEARTH_HEADLESS", "1");
    CHECK(host_theme_system() == 0);
    set("SIMEARTH_SYSTEM_LOOK", "large");
    CHECK(host_theme_system() == HOST_SYSTEM_LARGE);
    set("SIMEARTH_SYSTEM_LOOK", "contrast,large");
    CHECK(host_theme_system() == (HOST_SYSTEM_LARGE | HOST_SYSTEM_CONTRAST));
    /* The real answer depends on the computer; reading it must work. */
    set("SIMEARTH_SYSTEM_LOOK", "");
    set("SIMEARTH_HEADLESS", "0");
    CHECK(host_theme_system() < 4);
    return ht_finish("host_theme_test");
}
