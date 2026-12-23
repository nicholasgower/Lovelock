/* pla_file.c - see pla_file.h. */
#include "pla_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* File offsets from the chunk table in docs/SAVE_FORMAT.md section 3. */
#define OFF_SIGNATURE       0x41u
#define OFF_SCENE_SELECTOR  39156u /* chunk 23 */
#define OFF_SCENARIO_ID     39810u /* chunk 90 */
#define OFF_NEW_PLANET_MODE 39812u /* chunk 91 */
#define OFF_CLOCK_DIGIT     39814u /* chunk 92 */
#define OFF_CLOCK_FRACTION  39816u /* chunk 93 */
#define OFF_CLOCK_AGE       39820u /* chunk 94 */

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)le16(p) | ((uint32_t)le16(p + 2) << 16);
}

unsigned pla_validate(const uint8_t *data, size_t size)
{
    unsigned errors = size == PLA_FILE_SIZE ? 0 : PLA_ERR_SIZE;
    if (size < PLA_HEADER_SIZE) return errors;
    if (memcmp(data + OFF_SIGNATURE, "CITYMCRP", 8) != 0)
        errors |= PLA_ERR_SIGNATURE;
    if (!memchr(data + PLA_NAME_OFFSET, 0, PLA_NAME_LEN))
        errors |= PLA_ERR_NAME;
    return errors;
}

int pla_read_meta(const uint8_t *data, size_t size, PlaMeta *meta)
{
    memset(meta, 0, sizeof *meta);
    if (pla_validate(data, size) & (PLA_ERR_SIZE | PLA_ERR_SIGNATURE)) return 0;
    memcpy(meta->name, data + PLA_NAME_OFFSET, PLA_NAME_LEN);
    meta->clock_age = le32(data + OFF_CLOCK_AGE);
    meta->clock_fraction = le32(data + OFF_CLOCK_FRACTION);
    meta->clock_digit = le16(data + OFF_CLOCK_DIGIT);
    meta->scenario_id = le16(data + OFF_SCENARIO_ID);
    meta->new_planet_mode = le16(data + OFF_NEW_PLANET_MODE);
    meta->scene_selector = le16(data + OFF_SCENE_SELECTOR);
    return 1;
}

unsigned pla_file_check(const char *path, PlaMeta *meta)
{
    if (meta) memset(meta, 0, sizeof *meta);
    FILE *f = fopen(path, "rb");
    if (!f) return PLA_ERR_IO;
    unsigned errors = PLA_ERR_IO;
    uint8_t *buf = (uint8_t *)malloc(PLA_FILE_SIZE + 1u);
    if (buf) {
        /* One extra byte is enough to notice an oversized file. */
        size_t n = fread(buf, 1, PLA_FILE_SIZE + 1u, f);
        if (!ferror(f)) {
            errors = pla_validate(buf, n);
            if (meta) (void)pla_read_meta(buf, n, meta);
        }
        free(buf);
    }
    fclose(f);
    return errors;
}

const char *pla_error_text(unsigned errors)
{
    if (errors & PLA_ERR_IO) return "file cannot be read";
    if (errors & PLA_ERR_SIZE) return "wrong file size";
    if (errors & PLA_ERR_SIGNATURE) return "missing CITYMCRP signature";
    if (errors & PLA_ERR_NAME) return "planet name is not terminated";
    return "ok";
}
