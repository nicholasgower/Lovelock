/* pla_file.c - see pla_file.h. */
#include "pla_file.h"
#include "host_path.h"
#include "host_text.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* File offsets from the chunk table in docs/SAVE_FORMAT.md section 3. */
#define OFF_SIGNATURE       0x41u
#define OFF_EARTH_SCENARIO  39130u /* chunk 12 */
#define OFF_SCENE_SELECTOR  39156u /* chunk 23 */
#define OFF_STEP_COUNT      39158u /* chunk 24 */
#define OFF_MEAN_ELEVATION  39164u /* chunk 27 */
#define OFF_SEA_LEVEL       39374u /* chunk 39 */
#define OFF_FOSSILS         39436u /* chunk 51 */
#define OFF_ATOMIC_FUEL     39440u /* chunk 52 */
#define OFF_FOOD            39444u /* chunk 53 */
#define OFF_POPULATION      39448u /* chunk 54 */
#define OFF_LAND_CELLS      39452u /* chunk 55 */
#define OFF_BIOMASS         39456u /* chunk 56 */
#define OFF_SCENARIO_ID     39810u /* chunk 90 */
#define OFF_NEW_PLANET_MODE 39812u /* chunk 91 */
#define OFF_CLOCK_DIGIT     39814u /* chunk 92 */
#define OFF_CLOCK_FRACTION  39816u /* chunk 93 */
#define OFF_CLOCK_AGE       39820u /* chunk 94 */
#define OFF_OMEGA_SPENT     39824u /* chunk 95 */
#define OFF_OMEGA_LIMIT     39828u /* chunk 96 */
#define OFF_HISTORY_COUNT   39833u /* chunk 98 */

/* Limits of the game's clock (fn_03D96). */
#define TIMESCALE_LAST      6u
#define CLOCK_FRACTION_END  1000000u
#define CLOCK_DIGIT_END     10u
#define CLOCK_AGE_LAST      10000u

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

static int read_fields(const uint8_t *data, size_t size, PlaMeta *meta)
{
    memset(meta, 0, sizeof *meta);
    if (size != PLA_FILE_SIZE) return 0;
    memcpy(meta->name, data + PLA_NAME_OFFSET, PLA_NAME_LEN);
    meta->clock_age = le32(data + OFF_CLOCK_AGE);
    meta->clock_fraction = le32(data + OFF_CLOCK_FRACTION);
    meta->clock_digit = le16(data + OFF_CLOCK_DIGIT);
    meta->scenario_id = le16(data + OFF_SCENARIO_ID);
    meta->new_planet_mode = le16(data + OFF_NEW_PLANET_MODE);
    meta->scene_selector = le16(data + OFF_SCENE_SELECTOR);
    meta->earth_scenario = data[OFF_EARTH_SCENARIO];
    meta->step_count = (int16_t)le16(data + OFF_STEP_COUNT);
    meta->mean_elevation = le16(data + OFF_MEAN_ELEVATION);
    meta->sea_level = le16(data + OFF_SEA_LEVEL);
    meta->fossils = le32(data + OFF_FOSSILS);
    meta->atomic_fuel = le32(data + OFF_ATOMIC_FUEL);
    meta->food = le32(data + OFF_FOOD);
    meta->population = le32(data + OFF_POPULATION);
    meta->land_cells = le32(data + OFF_LAND_CELLS);
    meta->biomass = le32(data + OFF_BIOMASS);
    meta->omega_spent = le32(data + OFF_OMEGA_SPENT);
    meta->omega_limit = le32(data + OFF_OMEGA_LIMIT);
    meta->history_count = (int16_t)le16(data + OFF_HISTORY_COUNT);
    return 1;
}

int pla_read_meta(const uint8_t *data, size_t size, PlaMeta *meta)
{
    if (!(pla_validate(data, size) & (PLA_ERR_SIZE | PLA_ERR_SIGNATURE)))
        return read_fields(data, size, meta);
    memset(meta, 0, sizeof *meta);
    return 0;
}

unsigned pla_load_check(const uint8_t *data, size_t size, PlaMeta *meta)
{
    PlaMeta m;
    unsigned errors = pla_validate(data, size) &
                      ~(unsigned)(PLA_ERR_NAME | PLA_ERR_SIGNATURE);
    if (read_fields(data, size, &m)) {
        if (m.scene_selector < 1 || m.scene_selector > TIMESCALE_LAST)
            errors |= PLA_ERR_TIMESCALE;
        if (m.clock_fraction >= CLOCK_FRACTION_END ||
            m.clock_digit >= CLOCK_DIGIT_END)
            errors |= PLA_ERR_CLOCK;
        if (m.clock_age > CLOCK_AGE_LAST) errors |= PLA_ERR_AGE;
    }
    if (meta) *meta = m;
    return errors;
}

uint8_t *pla_stream_read(FILE *f, size_t *size)
{
    *size = 0;
    errno = 0;
    /* One extra byte is enough to notice an oversized file. */
    uint8_t *buf = (uint8_t *)malloc(PLA_FILE_SIZE + 1u);
    int err = buf ? 0 : ENOMEM;
    if (buf) {
        *size = fread(buf, 1, PLA_FILE_SIZE + 1u, f);
        if (ferror(f)) {
            err = errno ? errno : EIO;
            free(buf);
            buf = NULL;
            *size = 0;
        }
    }
    fclose(f);
    errno = err;
    return buf;
}

uint8_t *pla_file_read(const char *path, size_t *size)
{
    *size = 0;
    FILE *f = host_fopen_wait(path, "rb");
    return f ? pla_stream_read(f, size) : NULL;
}

unsigned pla_file_check(const char *path, PlaMeta *meta)
{
    if (meta) memset(meta, 0, sizeof *meta);
    size_t n;
    uint8_t *buf = pla_file_read(path, &n);
    if (!buf) return PLA_ERR_IO;
    unsigned errors = pla_validate(buf, n);
    if (meta) (void)pla_read_meta(buf, n, meta);
    free(buf);
    return errors;
}

const char *pla_error_text(unsigned errors)
{
    if (errors & PLA_ERR_IO) return "file cannot be read";
    if (errors & PLA_ERR_SIZE) return "wrong file size";
    if (errors & PLA_ERR_SIGNATURE) return "missing CITYMCRP signature";
    if (errors & PLA_ERR_NAME) return "planet name is not terminated";
    if (errors & PLA_ERR_TIMESCALE) return "timescale is not 1..6";
    if (errors & PLA_ERR_CLOCK) return "clock is out of range";
    if (errors & PLA_ERR_AGE) return "planet is older than 10,000 million years";
    return "ok";
}

const char *pla_load_error_text(unsigned errors)
{
    if (errors & PLA_ERR_IO)
        return host_text("save.bad_io", "The file could not be read.");
    if (errors & PLA_ERR_SIGNATURE)
        return host_text("save.bad_signature", "This is not a SimEarth planet.");
    if (errors & PLA_ERR_SIZE)
        return host_text("save.bad_size",
                         "This save is incomplete or has extra data.");
    if (errors & PLA_ERR_TIMESCALE)
        return host_text("save.bad_timescale",
                         "This save is damaged: its time scale is not valid.");
    if (errors & PLA_ERR_CLOCK)
        return host_text("save.bad_clock",
                         "This save is damaged: its date is not valid.");
    if (errors & PLA_ERR_AGE)
        return host_text("save.too_old",
                         "This planet has died of old age and cannot continue.");
    return "";
}
