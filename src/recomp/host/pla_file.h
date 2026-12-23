/*
 * pla_file.h - read-only validation and metadata for SimEarth .pla saves.
 *
 * Mirrors the error rules of tools/save_format.py validate_save(); the layout
 * is documented in docs/SAVE_FORMAT.md.  Nothing here writes a save: the
 * lifted guest writer is the only serializer.
 */
#ifndef SIMEARTH_HOST_PLA_FILE_H
#define SIMEARTH_HOST_PLA_FILE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PLA_FILE_SIZE   40987u
#define PLA_HEADER_SIZE 128u
#define PLA_NAME_OFFSET 0x02u
#define PLA_NAME_LEN    22u

/* Chunk 1, the primary map: 8192 little-endian words, index x * 64 + y. */
#define PLA_TERRAIN_OFFSET 128u

/* Bit set returned by the validators; 0 means valid. */
enum {
    PLA_ERR_SIZE      = 1,  /* not exactly PLA_FILE_SIZE bytes */
    PLA_ERR_SIGNATURE = 2,  /* missing "CITYMCRP" at 0x41 */
    PLA_ERR_NAME      = 4,  /* planet name fills all 22 bytes without a NUL */
    PLA_ERR_IO        = 8,  /* file could not be opened or read */
    /* Only from pla_load_check(): */
    PLA_ERR_TIMESCALE = 16, /* selector not 1..6; the game exits on its next step */
    PLA_ERR_CLOCK     = 32, /* a fraction or digit the game's clock never holds */
    PLA_ERR_AGE       = 64  /* past age 10,000; the planet dies as it loads */
};

/* What docs/SAVE_FORMAT.md section 3 establishes.  Values whose unit is not
 * known there (population, biomass, fossils, fuel, food) are bare numbers. */
typedef struct PlaMeta {
    char     name[PLA_NAME_LEN + 1]; /* raw CP437 bytes, always terminated */
    uint32_t clock_age;              /* chunk 94: million years */
    uint32_t clock_fraction;         /* chunk 93: years, 0..999999 */
    uint16_t clock_digit;            /* chunk 92: tenths of a year, 0..9 */
    uint16_t scenario_id;            /* chunk 90: 4=Random ... 11=DaisyWorld */
    uint16_t new_planet_mode;        /* chunk 91: 0 Experimental .. 3 Hard */
    uint16_t scene_selector;         /* chunk 23: timescale 1..6 */
    uint8_t  earth_scenario;         /* chunk 12 */
    int16_t  step_count;             /* chunk 24: simulation step counter */
    uint16_t mean_elevation;         /* chunk 27: 0..31 */
    uint16_t sea_level;              /* chunk 39: threshold, 0..31 */
    uint32_t fossils;                /* chunk 51 */
    uint32_t atomic_fuel;            /* chunk 52 */
    uint32_t food;                   /* chunk 53 */
    uint32_t population;             /* chunk 54 */
    uint32_t land_cells;             /* chunk 55: of 8192 */
    uint32_t biomass;                /* chunk 56 */
    uint32_t omega_spent;            /* chunk 95 */
    uint32_t omega_limit;            /* chunk 96: 0xFFFFFFFF = unlimited */
    int16_t  history_count;          /* chunk 98 */
} PlaMeta;

unsigned pla_validate(const uint8_t *data, size_t size);

/* Returns 1 and fills meta when size and signature are valid, else 0. */
int pla_read_meta(const uint8_t *data, size_t size, PlaMeta *meta);

/* May the game load this?  Stricter than pla_validate() about values that
 * destroy the running planet or end the game.  It accepts a name without a NUL:
 * the game can write one, and its loader terminates it.  A missing signature is
 * accepted as well, because the game's loader does not look at it.  An odd scenario id is
 * not refused either, because its effect is not known.  meta may be NULL; it is
 * filled whenever the size is right, so a refused save can still be described. */
unsigned pla_load_check(const uint8_t *data, size_t size, PlaMeta *meta);

/* Read a whole file into memory, so that what was checked is also what gets
 * loaded.  Returns a buffer for free(), or NULL if the file cannot be read.  A
 * file that is too long is cut at PLA_FILE_SIZE + 1 bytes, which the checks above
 * refuse. */
uint8_t *pla_file_read(const char *path, size_t *size);

/* The same from an open file, which it closes.  After a failure errno is set. */
uint8_t *pla_stream_read(FILE *f, size_t *size);

/* Validate a file on disk.  meta may be NULL; it is zeroed when unreadable. */
unsigned pla_file_check(const char *path, PlaMeta *meta);

/* Short text for the most important error in the set, for logs. */
const char *pla_error_text(unsigned errors);

/* One sentence for the player about the most important error; "" for none. */
const char *pla_load_error_text(unsigned errors);

#endif
