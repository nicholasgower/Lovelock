/* Read-only snapshot of documented SimEarth state; see guest_state.h. */
#include "guest_state.h"

#include "recomp_symbols.h"

#include <stdio.h>
#include <string.h>

typedef char guest_name_size_matches_catalog[
    SIMEARTH_SYM_PLANET_NAME_FIELD_SIZE == GUEST_PLANET_NAME_MAX ? 1 : -1];

/* All fields used here lie in conventional memory below the video window. */
#define GUEST_STATE_MIN_MEM 0xA0000u

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return (uint16_t)(m[at] | (m[at + 1] << 8));
}

static uint32_t rd32(const uint8_t *m, uint32_t at)
{
    return (uint32_t)rd16(m, at) | ((uint32_t)rd16(m, at + 2) << 16);
}

int guest_state_read(const uint8_t *mem, size_t mem_size, GuestState *out)
{
    memset(out, 0, sizeof *out);
    if (!mem || mem_size < GUEST_STATE_MIN_MEM) return 0;

    out->timescale = rd16(mem, SIMEARTH_SYM_SCENARIO_SELECTOR_WORD_LINEAR);
    out->planet_loaded = out->timescale >= GUEST_TIMESCALE_GEOLOGIC &&
                         out->timescale <= GUEST_TIMESCALE_TERRAFORM;
    const uint8_t *name = mem + SIMEARTH_SYM_PLANET_NAME_FIELD_LINEAR;
    for (int i = 0; i < GUEST_PLANET_NAME_MAX && name[i]; i++)
        out->planet_name[i] = (char)name[i];
    out->scenario_id = rd16(mem, SIMEARTH_SYM_SCENARIO_ID_WORD_LINEAR);
    out->time_age = rd32(mem, SIMEARTH_SYM_SCENARIO_TIME_AGE_LINEAR);
    out->time_fraction = rd32(mem, SIMEARTH_SYM_SCENARIO_TIME_FRACTION_LINEAR);
    out->time_digit = rd16(mem, SIMEARTH_SYM_SCENARIO_TIME_DIGIT_LINEAR);
    out->relative_date = mem[SIMEARTH_SYM_RELATIVE_DATE_FLAG_LINEAR] != 0;
    out->speed_mode = rd16(mem, SIMEARTH_SYM_SPEED_MODE_LINEAR);
    out->paused = mem[SIMEARTH_SYM_SIM_PAUSE_FLAG_LINEAR] != 0;
    return out->planet_loaded;
}

#define DGROUP_LINEAR (SIMEARTH_SYM_UI_WINDOW_STACK_SEGMENT * 16u)

int guest_ui_idle(const uint8_t *mem, size_t mem_size)
{
    if (!mem || mem_size < GUEST_STATE_MIN_MEM) return 0;
    const uint8_t *d = mem + DGROUP_LINEAR;
    /* 1396 is a byte in the segment that C472 names. */
    uint32_t file_cmd = (rd16(d, 0xC472) * 16u + 0x1396u) & 0xFFFFFu;
    return !rd16(d, 0x10D4) &&                      /* fn_04CA4 is running */
           file_cmd < GUEST_STATE_MIN_MEM && !mem[file_cmd] &&
           !rd16(d, SIMEARTH_SYM_UI_EVENT_QUEUE_COUNT_OFFSET) &&
           !d[0xA424] &&                            /* event taken, not read */
           rd16(d, SIMEARTH_SYM_UI_OPEN_MENU_INDEX_OFFSET) == 0xFFFF;
}

int guest_state_equal(const GuestState *a, const GuestState *b)
{
    return a->planet_loaded == b->planet_loaded &&
           a->timescale == b->timescale &&
           strcmp(a->planet_name, b->planet_name) == 0 &&
           a->scenario_id == b->scenario_id &&
           a->time_age == b->time_age &&
           a->time_fraction == b->time_fraction &&
           a->time_digit == b->time_digit &&
           a->relative_date == b->relative_date &&
           a->speed_mode == b->speed_mode &&
           a->paused == b->paused;
}

int guest_state_same_planet(const GuestState *a, const GuestState *b)
{
    return b->planet_loaded && a->scenario_id == b->scenario_id &&
           !strcmp(a->planet_name, b->planet_name) && b->time_age >= a->time_age;
}

const char *guest_scenario_name(uint16_t scenario_id)
{
    static const char *const names[] = {
        "Random World", "Aquarium", "Stag Nation", "Earth Cambrian",
        "Earth Modern", "Mars", "Venus", "DaisyWorld"
    };
    if (scenario_id < 4 || scenario_id > 11) return NULL;
    return names[scenario_id - 4];
}

const char *guest_speed_name(uint16_t speed_mode)
{
    static const char *const names[] = {
        "Fast", "Moderate", "Slow", "Paused", "Ultra Fast", "Uncapped"
    };
    if (speed_mode >= sizeof names / sizeof names[0]) return NULL;
    return names[speed_mode];
}

void guest_state_format_clock(const GuestState *s, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!s->planet_loaded) return;

    unsigned long age = (unsigned long)s->time_age;
    unsigned long years = (unsigned long)s->time_fraction;
    unsigned digit = s->time_digit % 10u;

    if (!s->relative_date) {
        /* "%ld,%03d" or "%ld", then ",", "%03ld," and "%03ld.%c". */
        char head[32];
        if (age / 1000)
            snprintf(head, sizeof head, "%lu,%03lu", age / 1000, age % 1000);
        else
            snprintf(head, sizeof head, "%lu", age);
        snprintf(out, out_size, "%s,%03lu,%03lu.%u Years", head,
                 years / 1000, years % 1000, digit);
        return;
    }
    /* "%ld.%c" plus a unit; the jump table at 03D4:01C4 picks the scale. */
    switch (s->timescale) {
    case GUEST_TIMESCALE_GEOLOGIC:
        snprintf(out, out_size, "%lu.%lu Billion Years",
                 age / 1000, (age / 100) % 10);
        break;
    case GUEST_TIMESCALE_EVOLUTION:
    case GUEST_TIMESCALE_DAISYWORLD:
        snprintf(out, out_size, "%lu.%lu Million Years",
                 age % 1000, (years / 100000) % 10);
        break;
    case GUEST_TIMESCALE_CIVILIZED:
        snprintf(out, out_size, "%lu.%lu Thousand Years",
                 years / 1000, (years / 100) % 10);
        break;
    default:
        snprintf(out, out_size, "%lu.%u Years", years % 1000, digit);
        break;
    }
}

/* Unicode code points for CP437 bytes 0x80..0xFF. */
static const uint16_t g_cp437_high[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0
};

size_t guest_cp437_to_utf8(const char *in, char *out, size_t out_size)
{
    size_t n = 0;
    if (!out || out_size == 0) return 0;
    for (; in && *in; in++) {
        unsigned c = (unsigned char)*in;
        unsigned cp = c < 0x20 || c == 0x7F ? ' '
                    : c < 0x80 ? c : g_cp437_high[c - 0x80];
        size_t need = cp < 0x80 ? 1 : cp < 0x800 ? 2 : 3;
        if (n + need >= out_size) break;
        if (need == 1) {
            out[n++] = (char)cp;
        } else if (need == 2) {
            out[n++] = (char)(0xC0 | (cp >> 6));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            out[n++] = (char)(0xE0 | (cp >> 12));
            out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[n] = '\0';
    return n;
}

void guest_state_format_name(const GuestState *s, char *out, size_t out_size)
{
    if (!out || !out_size) return;
    out[0] = '\0';
    if (!s->planet_loaded) return;
    guest_cp437_to_utf8(s->planet_name, out, out_size);
    const char *scenario = guest_scenario_name(s->scenario_id);
    if (!out[0]) snprintf(out, out_size, "%s", scenario ? scenario : "?");
}

size_t guest_state_format_planet(const GuestState *s, char *out, size_t out_size)
{
    char name[GUEST_PLANET_NAME_MAX * 3 + 1], clock[64];
    if (!out || !out_size) return 0;
    out[0] = '\0';
    if (!s->planet_loaded) return 0;
    guest_state_format_name(s, name, sizeof name);
    guest_state_format_clock(s, clock, sizeof clock);
    snprintf(out, out_size, "%s, %s", name, clock);
    return strlen(out);
}
