/* Window title text built from a guest state snapshot; see window_title.h. */
#include "host_text.h"
#include "window_title.h"

#include <stdio.h>
#include <string.h>

/* The planet name (and scenario) as UTF-8, trimmed.  A name that looks like a path keeps only
 * its last component, so a folder can never reach the title bar. */
static void title_name(const GuestState *s, char *out, size_t out_size)
{
    const char *raw = s->planet_name;
    const char *cut = strrchr(raw, '\\');
    if (cut) raw = cut + 1;
    if (raw[0] && raw[1] == ':') raw += 2;
    while (*raw == ' ') raw++;
    size_t n = guest_cp437_to_utf8(raw, out, out_size);
    while (n > 0 && out[n - 1] == ' ') out[--n] = '\0';
    /* Name the scenario too, unless the planet name already says it. */
    const char *scenario = guest_scenario_name(s->scenario_id);
    if (n == 0 || (scenario && strncmp(scenario, out, n) == 0))
        snprintf(out, out_size, "%s", scenario ? scenario : host_text("title.untitled", "Untitled planet"));
    else if (scenario)
        snprintf(out + n, out_size - n, " (%s)", scenario);
}

/* Copy with a "..." ending when src does not fit; never splits UTF-8. */
static void copy_ellipsis(char *out, size_t out_size, const char *src)
{
    size_t n = strlen(src);
    if (n < out_size) {
        memcpy(out, src, n + 1);
        return;
    }
    size_t dots = out_size > 4 ? 3 : 0;
    n = out_size - 1 - dots;
    while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    memcpy(out, src, n);
    memcpy(out + n, "...", dots);
    out[n + dots] = '\0';
}

void window_title_format(const GuestState *s, int assisted, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    if (!s || !s->planet_loaded) {
        copy_ellipsis(out, out_size, WINDOW_TITLE_STATIC);
        return;
    }
    char name[GUEST_PLANET_NAME_MAX * 3 + 24];
    char clock[64];
    char full[WINDOW_TITLE_MAX * 2];
    title_name(s, name, sizeof name);
    guest_state_format_clock(s, clock, sizeof clock);
    const char *speed = guest_speed_name(s->paused ? GUEST_SPEED_PAUSE
                                                   : s->speed_mode);
    snprintf(full, sizeof full, WINDOW_TITLE_STATIC "%s - %s, %s%s%s",
             assisted ? " (assisted)" : "", name, clock, speed ? " - " : "", speed ? speed : "");
    copy_ellipsis(out, out_size, full);
}

int window_title_update(WindowTitle *t, const GuestState *s)
{
    if (t->valid && t->assisted == t->last_assisted &&
        guest_state_equal(&t->last, s)) return 0;
    char text[WINDOW_TITLE_MAX];
    window_title_format(s, t->assisted, text, sizeof text);
    t->last = *s;
    t->last_assisted = t->assisted;
    if (t->valid && strcmp(text, t->text) == 0) return 0;
    t->valid = 1;
    memcpy(t->text, text, sizeof text);
    return 1;
}
