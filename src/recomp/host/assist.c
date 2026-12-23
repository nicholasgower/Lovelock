/* assist.c - see assist.h. */
#include "assist.h"

#include "host_text.h"

#include <stdio.h>
#include <string.h>

typedef struct Text { const char *key, *en; } Text;

static const struct {
    Text label;
    int values;
    Text value[3];
    Text on[3];                 /* in the summary */
} g_def[ASSIST_COUNT] = {
    { { "assist.disasters", "Random disasters" }, 3,
      { { "assist.disasters.normal", "Normal" }, { "assist.disasters.fewer", "Fewer" },
        { "assist.disasters.off", "Off" } },
      { { NULL, NULL }, { "assist.on.fewer", "Fewer disasters" },
        { "assist.on.none", "No disasters" } } },
    { { "assist.energy", "Free energy" }, 2,
      { { "assist.off", "Off" }, { "assist.on", "On" }, { NULL, NULL } },
      { { NULL, NULL }, { "assist.on.energy", "Free energy" }, { NULL, NULL } } },
};

static int g_value[ASSIST_COUNT];
static int g_ended;

int assist_active(void)
{
    for (int i = 0; i < ASSIST_COUNT; i++)
        if (g_value[i]) return 1;
    return 0;
}

int assist_get(AssistId id)
{
    return (unsigned)id < ASSIST_COUNT ? g_value[id] : 0;
}

int assist_values(AssistId id)
{
    return (unsigned)id < ASSIST_COUNT ? g_def[id].values : 0;
}

void assist_set(AssistId id, int value)
{
    if (value >= 0 && value < assist_values(id)) g_value[id] = value;
}

void assist_all_off(void)
{
    memset(g_value, 0, sizeof g_value);
}

void assist_new_planet(void)
{
    if (assist_active()) g_ended = 1;
    assist_all_off();
}

int assist_take_ended(void)
{
    int ended = g_ended;
    g_ended = 0;
    return ended;
}

const char *assist_label(AssistId id)
{
    return (unsigned)id < ASSIST_COUNT ?
        host_text(g_def[id].label.key, g_def[id].label.en) : "";
}

const char *assist_value_name(AssistId id, int value)
{
    if (value < 0 || value >= assist_values(id)) return "";
    return host_text(g_def[id].value[value].key, g_def[id].value[value].en);
}

const char *assist_summary(char *out, size_t out_size)
{
    size_t n = 0;
    if (!out_size) return out;
    out[0] = '\0';
    for (int i = 0; i < ASSIST_COUNT && n < out_size; i++) {
        if (!g_value[i]) continue;
        const Text *t = &g_def[i].on[g_value[i]];
        n += (size_t)snprintf(out + n, out_size - n, "%s%s", n ? ", " : "",
                              host_text(t->key, t->en));
    }
    return out;
}
