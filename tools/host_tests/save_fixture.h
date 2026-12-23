/*
 * save_fixture.h - made-up planet files for host tests.  No game data.
 */
#ifndef LOVELOCK_SAVE_FIXTURE_H
#define LOVELOCK_SAVE_FIXTURE_H

#include "host_test.h"
#include "recomp/host/host_path.h"
#include "recomp/host/pla_file.h"

#ifdef _WIN32
#include <sys/utime.h>
#define fixture_utimbuf _utimbuf
#define fixture_utime _utime
#else
#include <utime.h>
#define fixture_utimbuf utimbuf
#define fixture_utime utime
#endif

static uint8_t sf_data[PLA_FILE_SIZE + 64];

static void sf_put(size_t at, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++) sf_data[at + i] = (uint8_t)(v >> (8 * i));
}

/* A loadable planet: Earth Modern, technology time scale, sea level 10, land of
 * every height in the west and sea of every depth in the east. */
static void sf_planet(const char *name, uint32_t age)
{
    memset(sf_data, 0, sizeof sf_data);
    snprintf((char *)sf_data + PLA_NAME_OFFSET, PLA_NAME_LEN, "%s", name);
    memcpy(sf_data + 0x41, "CITYMCRP", 8);
    for (uint32_t x = 0; x < 128; x++)
        for (uint32_t y = 0; y < 64; y++)
            sf_put(PLA_TERRAIN_OFFSET + 2 * (x * 64 + y),
                   x < 64 ? 5 + (x + y) % 27 : 0x8000 + (x + y) % 12, 2);
    sf_put(39156, 4, 2);        /* time scale */
    sf_put(39374, 10, 2);       /* sea level */
    sf_put(39810, 8, 2);        /* planet type */
    sf_put(39814, 3, 2);
    sf_put(39816, 1990, 4);
    sf_put(39820, age, 4);
}

static int sf_write(const char *path, size_t size, long when)
{
    struct fixture_utimbuf t = { when, when };
    FILE *f = host_fopen(path, "wb");
    int ok = f && fwrite(sf_data, 1, size, f) == size;
    if (f && fclose(f) != 0) ok = 0;
    return ok && (!when || fixture_utime(path, &t) == 0);
}

/* Is the file exactly what sf_data holds now? */
static int sf_same(const char *path, size_t size)
{
    static uint8_t buf[sizeof sf_data + 1];
    FILE *f = host_fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    return n == size && !memcmp(buf, sf_data, n);
}

static int sf_there(const char *path) { return host_path_kind(path) == HOST_PATH_FILE; }

#endif
