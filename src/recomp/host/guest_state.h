/* Read-only snapshot of documented SimEarth state for host features.
 *
 * Every field comes from a data entry in analysis/semantic_symbols.toml; the
 * catalog id is named beside it and the evidence is in that entry.  Reads go
 * straight to guest RAM: they never write, never run guest code and bypass the
 * memory hooks, so a snapshot is safe from any host poll point.
 *
 * This is the shared reader for host features.  Keep it additive. */
#ifndef GUEST_STATE_H
#define GUEST_STATE_H

#include <stddef.h>
#include <stdint.h>

#define GUEST_PLANET_NAME_MAX 22

/* Values of GuestState.speed_mode (speed_mode).  0..3 are the game's own; the
 * host's extra Speed menu rows add 4 and 5 (docs/MENU_SPEED.md). */
enum {
    GUEST_SPEED_FAST = 0,
    GUEST_SPEED_MODERATE = 1,
    GUEST_SPEED_SLOW = 2,
    GUEST_SPEED_PAUSE = 3,
    GUEST_SPEED_ULTRA_FAST = 4,
    GUEST_SPEED_UNCAPPED = 5
};

/* Values of GuestState.timescale (scenario_selector_word). */
enum {
    GUEST_TIMESCALE_NONE = 0,        /* no game in progress */
    GUEST_TIMESCALE_GEOLOGIC = 1,
    GUEST_TIMESCALE_EVOLUTION = 2,
    GUEST_TIMESCALE_CIVILIZED = 3,
    GUEST_TIMESCALE_TECHNOLOGY = 4,
    GUEST_TIMESCALE_DAISYWORLD = 5,
    GUEST_TIMESCALE_TERRAFORM = 6    /* Mars and Venus */
};

typedef struct GuestState {
    /* scenario_selector_word is 1..6.  main_loop makes the same nonzero test
     * before stepping, and scenario_time_update_format reports "No Game in
     * Progress" on 0.  The other fields are leftovers while this is 0. */
    int planet_loaded;
    uint16_t timescale;      /* scenario_selector_word (chunk 23) */
    /* planet_name_field: raw CP437 bytes, always NUL-terminated here. */
    char planet_name[GUEST_PLANET_NAME_MAX + 1];
    uint16_t scenario_id;    /* scenario_id_word (chunk 90), 4..11 */
    uint32_t time_age;       /* scenario_time_age (chunk 94): million years */
    uint32_t time_fraction;  /* scenario_time_fraction (chunk 93): years, 0..999999 */
    uint16_t time_digit;     /* scenario_time_digit (chunk 92): tenths of a year */
    int relative_date;       /* relative_date_flag: Speed -> Relative Date */
    uint16_t speed_mode;     /* speed_mode: GUEST_SPEED_* */
    int paused;              /* sim_pause_flag: main_loop skips steps */
} GuestState;

/* Fill *out from guest RAM.  Returns planet_loaded; a NULL or short mem gives
 * an all-zero snapshot. */
int guest_state_read(const uint8_t *mem, size_t mem_size, GuestState *out);

/* Nonzero when nothing is in the way of a new command: the event loop is not
 * running (menus, dialogs, notices and drags all run inside it), no event waits
 * and no File command is due.  This alone does not make it safe to call the
 * game, which may be in the middle of a step: use guest_command_submit_call(). */
int guest_ui_idle(const uint8_t *mem, size_t mem_size);

/* Nonzero when both snapshots hold the same values. */
int guest_state_equal(const GuestState *a, const GuestState *b);

/* Nonzero when b can be a later look at the planet in a: same scenario and name,
 * and not younger.  The age never runs backwards on one planet. */
int guest_state_same_planet(const GuestState *a, const GuestState *b);

/* New Planet menu name for a scenario id, or NULL if unknown. */
const char *guest_scenario_name(uint16_t scenario_id);

/* Speed menu name for a speed code, or NULL if unknown. */
const char *guest_speed_name(uint16_t speed_mode);

/* The date as the game's own title bar prints it (the format rules of
 * scenario_time_update_format), e.g. "4.5 Billion Years" for Relative Date or
 * "4,500,001,990.0 Years" for Absolute Date.  Empty without a planet. */
void guest_state_format_clock(const GuestState *s, char *out, size_t out_size);

/* The planet's name in UTF-8, with the scenario name for an unnamed one.  Empty
 * without a planet. */
void guest_state_format_name(const GuestState *s, char *out, size_t out_size);

/* "<planet name>, <date>" in UTF-8, with the scenario name for an unnamed
 * planet.  Empty without a planet.  Returns the length. */
size_t guest_state_format_planet(const GuestState *s, char *out, size_t out_size);

/* CP437 to UTF-8.  Control characters become spaces.  Never splits a UTF-8
 * sequence; returns the bytes written, excluding the NUL. */
size_t guest_cp437_to_utf8(const char *in, char *out, size_t out_size);

#endif
