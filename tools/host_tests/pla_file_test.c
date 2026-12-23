/*
 * pla_file_test.c - which .pla files may be loaded, and why not.
 *
 * host-test-sources: src/recomp/host/pla_file.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_path.c
 *
 * tools/save_atomic_test.py --selftest-only compares every metadata offset with
 * tools/save_format.py; this file covers the rules.
 */
#include "host_test.h"
#include "recomp/host/pla_file.h"

static uint8_t g_save[PLA_FILE_SIZE + 1];

static void put(size_t at, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++) g_save[at + i] = (uint8_t)(v >> (8 * i));
}

/* A minimal loadable save. */
static void fresh(void)
{
    memset(g_save, 0, sizeof g_save);
    memcpy(g_save + PLA_NAME_OFFSET, "Test World", 10);
    memcpy(g_save + 0x41, "CITYMCRP", 8);
    put(39156, 1, 2);           /* timescale */
    put(39810, 4, 2);           /* scenario */
    put(39820, 4500, 4);        /* age */
}

static unsigned load_check(void)
{
    return pla_load_check(g_save, PLA_FILE_SIZE, NULL);
}

/* The value at an offset, and what the load check says about it.  The writer's
 * own check must stay indifferent to all of them. */
static void value_case(size_t at, int bytes, uint32_t v, unsigned want)
{
    fresh();
    put(at, v, bytes);
    CHECKF(load_check() == want, "offset %u value %lu: %u, want %u",
           (unsigned)at, (unsigned long)v, load_check(), want);
    CHECK(pla_validate(g_save, PLA_FILE_SIZE) == 0);
}

int main(void)
{
    PlaMeta m;
    fresh();
    CHECK(pla_load_check(g_save, PLA_FILE_SIZE, &m) == 0);
    CHECK(strcmp(m.name, "Test World") == 0 && m.clock_age == 4500);
    CHECK(strcmp(pla_load_error_text(0), "") == 0);

    /* Truncated, padded, empty. */
    CHECK(pla_load_check(g_save, PLA_FILE_SIZE - 1, &m) == PLA_ERR_SIZE);
    CHECK(m.name[0] == 0 && m.clock_age == 0);
    CHECK(pla_load_check(g_save, PLA_FILE_SIZE + 1, NULL) == PLA_ERR_SIZE);
    CHECK(pla_load_check(g_save, 0, NULL) == PLA_ERR_SIZE);

    /* The game loads a planet without the signature, so it is not refused. */
    g_save[0x41] = 'X';
    CHECK(pla_validate(g_save, PLA_FILE_SIZE) == PLA_ERR_SIGNATURE);
    CHECK(pla_load_check(g_save, PLA_FILE_SIZE, &m) == 0 && m.clock_age == 4500);
    CHECK(!pla_read_meta(g_save, PLA_FILE_SIZE, &m) && m.clock_age == 0);
    CHECK(strcmp(pla_load_error_text(PLA_ERR_SIGNATURE | PLA_ERR_SIZE),
                 pla_load_error_text(PLA_ERR_SIGNATURE)) == 0);

    /* A full name is only an error for pla_validate(). */
    fresh();
    memset(g_save + PLA_NAME_OFFSET, 'A', PLA_NAME_LEN);
    CHECK(pla_validate(g_save, PLA_FILE_SIZE) == PLA_ERR_NAME);
    CHECK(pla_load_check(g_save, PLA_FILE_SIZE, &m) == 0);
    CHECK(strlen(m.name) == PLA_NAME_LEN);

    value_case(39156, 2, 0, PLA_ERR_TIMESCALE);
    value_case(39156, 2, 6, 0);
    value_case(39156, 2, 7, PLA_ERR_TIMESCALE);
    value_case(39156, 2, 99, PLA_ERR_TIMESCALE);
    value_case(39814, 2, 9, 0);
    value_case(39814, 2, 10, PLA_ERR_CLOCK);
    value_case(39816, 4, 999999, 0);
    value_case(39816, 4, 1000000, PLA_ERR_CLOCK);
    value_case(39816, 4, 0xFFFFFFFFu, PLA_ERR_CLOCK);
    value_case(39820, 4, 0, 0);
    value_case(39820, 4, 10000, 0);
    value_case(39820, 4, 10001, PLA_ERR_AGE);
    value_case(39820, 4, 0xFFFFFFFFu, PLA_ERR_AGE);
    value_case(39810, 2, 99, 0);        /* unknown scenario: not refused */

    /* A refused save can still be described. */
    fresh();
    put(39156, 99, 2);
    CHECK(pla_load_check(g_save, PLA_FILE_SIZE, &m) == PLA_ERR_TIMESCALE);
    CHECK(strcmp(m.name, "Test World") == 0 && m.scene_selector == 99);

    /* Every reason has its own sentence. */
    static const unsigned bits[] = {
        PLA_ERR_IO, PLA_ERR_SIGNATURE, PLA_ERR_SIZE, PLA_ERR_TIMESCALE,
        PLA_ERR_CLOCK, PLA_ERR_AGE
    };
    for (size_t i = 0; i < sizeof bits / sizeof bits[0]; i++) {
        CHECK(pla_load_error_text(bits[i])[0] != 0);
        for (size_t j = 0; j < i; j++)
            CHECK(strcmp(pla_load_error_text(bits[i]),
                         pla_load_error_text(bits[j])) != 0);
    }

    /* From disk: whole, too long, missing. */
    size_t n = 1;
    fresh();
    FILE *f = fopen("ok.pla", "wb");
    CHECK(f && fwrite(g_save, 1, PLA_FILE_SIZE, f) == PLA_FILE_SIZE);
    if (f) fclose(f);
    uint8_t *buf = pla_file_read("ok.pla", &n);
    CHECK(buf && n == PLA_FILE_SIZE && memcmp(buf, g_save, n) == 0);
    free(buf);
    f = fopen("ok.pla", "ab");
    if (f) { fwrite("padding", 1, 7, f); fclose(f); }
    buf = pla_file_read("ok.pla", &n);
    CHECK(buf && pla_load_check(buf, n, NULL) == PLA_ERR_SIZE);
    free(buf);
    CHECK(pla_file_read("absent.pla", &n) == NULL && n == 0);
    return ht_finish("pla_file");
}
