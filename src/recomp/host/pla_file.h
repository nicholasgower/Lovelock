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

#define PLA_FILE_SIZE   40987u
#define PLA_HEADER_SIZE 128u
#define PLA_NAME_OFFSET 0x02u
#define PLA_NAME_LEN    22u

/* Bit set returned by the validators; 0 means valid. */
enum {
    PLA_ERR_SIZE      = 1, /* not exactly PLA_FILE_SIZE bytes */
    PLA_ERR_SIGNATURE = 2, /* missing "CITYMCRP" at 0x41 */
    PLA_ERR_NAME      = 4, /* planet name fills all 22 bytes without a NUL */
    PLA_ERR_IO        = 8  /* file could not be opened or read */
};

typedef struct PlaMeta {
    char     name[PLA_NAME_LEN + 1]; /* raw guest bytes, always terminated */
    uint32_t clock_age;              /* chunk 94: whole-age counter */
    uint32_t clock_fraction;         /* chunk 93: 0..999999 */
    uint16_t clock_digit;            /* chunk 92: 0..9 */
    uint16_t scenario_id;            /* chunk 90: 4=Random ... 11=DaisyWorld */
    uint16_t random_world;           /* chunk 91 */
    uint16_t scene_selector;         /* chunk 23 */
} PlaMeta;

unsigned pla_validate(const uint8_t *data, size_t size);

/* Returns 1 and fills meta when size and signature are valid, else 0. */
int pla_read_meta(const uint8_t *data, size_t size, PlaMeta *meta);

/* Validate a file on disk.  meta may be NULL; it is zeroed when unreadable. */
unsigned pla_file_check(const char *path, PlaMeta *meta);

/* Short text for the most important error in the set. */
const char *pla_error_text(unsigned errors);

#endif
