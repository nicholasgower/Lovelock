/* host_motion.c - see host_motion.h. */
#include "host_motion.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* The value after "key =" at the start of a line, or NULL. */
static const char *value_of(const char *text, const char *key)
{
    size_t n = strlen(key);
    for (const char *p = text; p; p = strchr(p, '\n')) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (strncmp(p, key, n)) continue;
        const char *v = p + n;
        while (*v == ' ' || *v == '\t') v++;
        if (*v++ != '=') continue;
        while (*v == ' ' || *v == '\t') v++;
        return v;
    }
    return NULL;
}

int host_motion_file_reduced(const char *text)
{
    const char *gtk = value_of(text, "gtk-enable-animations");
    const char *kde = value_of(text, "AnimationDurationFactor");
    if (gtk && (*gtk == '0' || *gtk == 'f' || *gtk == 'F')) return 1;
    if (!kde || !isdigit((unsigned char)*kde)) return 0;
    while (*kde == '0' || *kde == '.') kde++;       /* 0, 0.0; not 0.5 */
    return !isdigit((unsigned char)*kde);
}

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__WIIU__)
static int file_reduced(const char *dir, const char *sub, const char *name)
{
    char path[1024], text[16384];
    if (snprintf(path, sizeof path, "%s%s/%s", dir, sub, name) >= (int)sizeof path)
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = '\0';
    return host_motion_file_reduced(text);
}
#endif

int host_motion_system_reduced(void)
{
    if (getenv("SIMEARTH_HEADLESS")) {
        const char *s = getenv("SIMEARTH_UI_OS_MOTION");
        return s && !strcmp(s, "0");
    }
#ifdef _WIN32
    BOOL on = TRUE;
    return SystemParametersInfoA(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) && !on;
#elif defined(__APPLE__) || defined(__WIIU__)
    return 0;
#else
    static const char *const file[] = { "kdeglobals", "gtk-4.0/settings.ini",
                                        "gtk-3.0/settings.ini" };
    const char *dir = getenv("XDG_CONFIG_HOME"), *sub = "";
    if (!dir || !*dir) {
        dir = getenv("HOME");
        sub = "/.config";
    }
    for (size_t i = 0; dir && *dir && i < sizeof file / sizeof file[0]; i++)
        if (file_reduced(dir, sub, file[i])) return 1;
    return 0;
#endif
}

int host_motion_reduced(int setting)
{
    return setting == HOST_MOTION_REDUCE ||
           (setting == HOST_MOTION_AUTO && host_motion_system_reduced());
}
