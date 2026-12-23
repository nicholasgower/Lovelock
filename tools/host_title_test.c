/* Game-free tests for src/recomp/host/guest_state.c and window_title.c.
 * Built and run by tools/host_title_test.py. */
#include "host/app_icon.h"
#include "host/guest_state.h"
#include "host/window_title.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks, g_failures;

static void check(int ok, const char *what, int line)
{
    g_checks++;
    if (ok) return;
    g_failures++;
    printf("FAIL line %d: %s\n", line, what);
}
#define CHECK(x) check((x) != 0, #x, __LINE__)

static void check_str(const char *got, const char *want, int line)
{
    g_checks++;
    if (strcmp(got, want) == 0) return;
    g_failures++;
    printf("FAIL line %d: got \"%s\", want \"%s\"\n", line, got, want);
}
#define CHECK_STR(got, want) check_str((got), (want), __LINE__)

#define MEM_BYTES 0x110000u
static uint8_t *g_mem;

/* Addresses are written out from docs/GUEST_ABI.md on purpose, so the test
 * also notices a wrong catalog entry. */
#define AT(seg, off) (((uint32_t)(seg) << 4) + (off))
static void put16(uint32_t at, unsigned v)
{
    g_mem[at] = (uint8_t)v;
    g_mem[at + 1] = (uint8_t)(v >> 8);
}
static void put32(uint32_t at, unsigned long v)
{
    put16(at, (unsigned)(v & 0xFFFF));
    put16(at + 2, (unsigned)(v >> 16));
}
static void put_planet(const char *name, unsigned selector, unsigned id,
                       unsigned long age, unsigned long frac, unsigned digit,
                       int relative, unsigned speed, int paused)
{
    memset(g_mem, 0, MEM_BYTES);
    memcpy(g_mem + AT(0x3B2D, 0xFF3D), name, strlen(name));
    put16(AT(0x5169, 0x0ABE), selector);
    put16(AT(0x5169, 0x0CF4), id);
    put32(AT(0x5169, 0x0CFC), age);
    put32(AT(0x5169, 0x0CF8), frac);
    put16(AT(0x3B2D, 0xFF26), digit);
    g_mem[AT(0x5169, 0x1B54)] = (uint8_t)relative;
    put16(AT(0x5169, 0x0D32), speed);
    g_mem[AT(0x5169, 0x0D23)] = (uint8_t)paused;
}

static const char *title(void)
{
    static char out[WINDOW_TITLE_MAX];
    GuestState s;
    guest_state_read(g_mem, MEM_BYTES, &s);
    window_title_format(&s, 0, out, sizeof out);
    return out;
}

static int valid_utf8(const char *p)
{
    const unsigned char *s = (const unsigned char *)p;
    while (*s) {
        int more = *s < 0x80 ? 0 : (*s & 0xE0) == 0xC0 ? 1
                 : (*s & 0xF0) == 0xE0 ? 2 : -1;
        if (more < 0) return 0;
        for (s++; more > 0; more--, s++)
            if ((*s & 0xC0) != 0x80) return 0;
    }
    return 1;
}

static void test_snapshot(void)
{
    GuestState s;
    uint8_t *before = (uint8_t *)malloc(MEM_BYTES);
    put_planet("Mars", 6, 9, 0x12345, 0xABCDE, 7, 1, 4, 1);
    memcpy(before, g_mem, MEM_BYTES);
    CHECK(guest_state_read(g_mem, MEM_BYTES, &s) == 1);
    CHECK(memcmp(before, g_mem, MEM_BYTES) == 0);
    free(before);
    CHECK(s.planet_loaded == 1);
    CHECK(s.timescale == GUEST_TIMESCALE_TERRAFORM);
    CHECK_STR(s.planet_name, "Mars");
    CHECK(s.scenario_id == 9);
    CHECK(s.time_age == 0x12345);
    CHECK(s.time_fraction == 0xABCDE);
    CHECK(s.time_digit == 7);
    CHECK(s.relative_date == 1);
    CHECK(s.speed_mode == GUEST_SPEED_ULTRA_FAST);
    CHECK(s.paused == 1);

    /* The field may use all 22 bytes with no terminator. */
    put_planet("ABCDEFGHIJKLMNOPQRSTUVWXYZ", 1, 4, 0, 0, 0, 0, 0, 0);
    guest_state_read(g_mem, MEM_BYTES, &s);
    CHECK_STR(s.planet_name, "ABCDEFGHIJKLMNOPQRSTUV");

    CHECK(guest_state_read(NULL, MEM_BYTES, &s) == 0);
    CHECK(s.planet_loaded == 0 && s.planet_name[0] == '\0');
    CHECK(guest_state_read(g_mem, 0x1000, &s) == 0);
    CHECK(s.planet_loaded == 0);
}

static void test_clock(void)
{
    /* Relative Date: one unit per timescale (jump table 03D4:01C4). */
    static const struct { unsigned sel; const char *want; } rel[] = {
        { 1, "4.5 Billion Years" }, { 2, "567.9 Million Years" },
        { 3, "987.6 Thousand Years" }, { 4, "654.3 Years" },
        { 5, "567.9 Million Years" }, { 6, "654.3 Years" }
    };
    GuestState s;
    char out[64];
    for (size_t i = 0; i < sizeof rel / sizeof rel[0]; i++) {
        put_planet("P", rel[i].sel, 4, 4567, 987654, 3, 1, 0, 0);
        guest_state_read(g_mem, MEM_BYTES, &s);
        guest_state_format_clock(&s, out, sizeof out);
        CHECK_STR(out, rel[i].want);
        s.relative_date = 0;
        guest_state_format_clock(&s, out, sizeof out);
        CHECK_STR(out, "4,567,987,654.3 Years");
    }
    put_planet("P", 1, 4, 97, 500000, 0, 0, 0, 0);
    guest_state_read(g_mem, MEM_BYTES, &s);
    guest_state_format_clock(&s, out, sizeof out);
    CHECK_STR(out, "97,500,000.0 Years");
    s.time_age = 10000;
    s.time_fraction = 5;
    guest_state_format_clock(&s, out, sizeof out);
    CHECK_STR(out, "10,000,000,005.0 Years");
    s.planet_loaded = 0;
    guest_state_format_clock(&s, out, sizeof out);
    CHECK_STR(out, "");
}

static void test_title(void)
{
    memset(g_mem, 0, MEM_BYTES);
    CHECK_STR(title(), "Lovelock");
    /* Leftovers of a finished game (selector cleared) stay hidden. */
    put_planet("Earth", 0, 8, 4500, 1990, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock");
    put_planet("Earth", 7, 8, 4500, 1990, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock");
    CHECK(strcmp((window_title_format(NULL, 0, (char *)g_mem, 64), (char *)g_mem),
                 "Lovelock") == 0);

    static const char *const speeds[] = {
        "Fast", "Moderate", "Slow", "Paused", "Ultra Fast", "Uncapped"
    };
    for (unsigned i = 0; i < 6; i++) {
        char want[96];
        put_planet("Mars", 6, 9, 0, 12, 4, 0, i, 0);
        snprintf(want, sizeof want, "Lovelock - Mars, 0,000,012.4 Years - %s",
                 speeds[i]);
        CHECK_STR(title(), want);
        g_mem[AT(0x5169, 0x0D23)] = 1;
        CHECK_STR(title(), "Lovelock - Mars, 0,000,012.4 Years - Paused");
    }
    put_planet("Mars", 6, 9, 0, 12, 4, 0, 99, 0);
    CHECK_STR(title(), "Lovelock - Mars, 0,000,012.4 Years");

    /* Scenario: added unless the name already says it. */
    put_planet("Earth", 2, 7, 3900, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - Earth Cambrian, 3,900,000,000.0 Years - Fast");
    put_planet("Gaia  ", 6, 10, 0, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - Gaia (Venus), 0,000,000.0 Years - Fast");
    put_planet("Gaia", 6, 0, 0, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - Gaia, 0,000,000.0 Years - Fast");
    put_planet("   ", 5, 11, 0, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - DaisyWorld, 0,000,000.0 Years - Fast");
    put_planet("", 1, 0, 0, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - Untitled planet, 0,000,000.0 Years - Fast");

    /* A path in the name never reaches the title. */
    put_planet("C:\\USERS\\ME\\TEST.PLA", 1, 0, 0, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - TEST.PLA, 0,000,000.0 Years - Fast");
    put_planet("C:TEST", 1, 0, 0, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - TEST, 0,000,000.0 Years - Fast");
}

static void test_cp437(void)
{
    char out[8];
    put_planet("Ga\x8B" "a \xE0\xFB\x01!", 1, 0, 0, 0, 0, 0, 0, 0);
    CHECK_STR(title(), "Lovelock - Ga\xC3\xAF" "a \xCE\xB1\xE2\x88\x9A !, "
                       "0,000,000.0 Years - Fast");
    for (int c = 1; c < 256; c++) {
        char in[2] = { (char)c, 0 };
        size_t n = guest_cp437_to_utf8(in, out, sizeof out);
        CHECK(n >= 1 && n <= 3 && n == strlen(out) && valid_utf8(out));
    }
    /* Too small for the next character: stop before it. */
    CHECK(guest_cp437_to_utf8("a\xDB", out, 4) == 1);
    CHECK_STR(out, "a");
    CHECK(guest_cp437_to_utf8("a\xDB", out, 5) == 4);
    CHECK(guest_cp437_to_utf8("a", out, 0) == 0);
    CHECK(guest_cp437_to_utf8(NULL, out, sizeof out) == 0);
}

static void test_truncation(void)
{
    GuestState s;
    char out[WINDOW_TITLE_MAX + 1];
    char full[WINDOW_TITLE_MAX];
    /* Worst case: 22 three-byte characters and the longest suffixes. */
    char name[23];
    memset(name, 0xDB, 22);
    name[22] = '\0';
    put_planet(name, 1, 7, 0xFFFFFFFFul, 999999, 9, 0, 4, 0);
    guest_state_read(g_mem, MEM_BYTES, &s);
    window_title_format(&s, 0, full, sizeof full);
    CHECK(strstr(full, "(Earth Cambrian)") != NULL);
    CHECK(strstr(full, "- Ultra Fast") != NULL);
    for (size_t cap = 1; cap <= strlen(full); cap++) {
        memset(out, 0x7E, sizeof out);
        window_title_format(&s, 0, out, cap);
        CHECK(strlen(out) < cap && valid_utf8(out) && out[cap] == 0x7E);
        if (cap > 4) CHECK(strcmp(out + strlen(out) - 3, "...") == 0);
    }
    window_title_format(&s, 0, out, 0);
}

static void test_update(void)
{
    WindowTitle t;
    GuestState s;
    memset(&t, 0, sizeof t);
    memset(g_mem, 0, MEM_BYTES);
    guest_state_read(g_mem, MEM_BYTES, &s);
    CHECK(window_title_update(&t, &s) == 1);
    CHECK_STR(t.text, "Lovelock");
    CHECK(window_title_update(&t, &s) == 0);
    /* The state changed but the visible title did not. */
    s.time_age = 5;
    CHECK(window_title_update(&t, &s) == 0);
    put_planet("Mars", 6, 9, 0, 12, 4, 1, 0, 0);
    guest_state_read(g_mem, MEM_BYTES, &s);
    CHECK(window_title_update(&t, &s) == 1);
    CHECK_STR(t.text, "Lovelock - Mars, 12.4 Years - Fast");
    CHECK(window_title_update(&t, &s) == 0);
    s.paused = 1;
    CHECK(window_title_update(&t, &s) == 1);
    CHECK_STR(t.text, "Lovelock - Mars, 12.4 Years - Paused");
    s.time_digit = 5;
    CHECK(window_title_update(&t, &s) == 1);
    /* An assist shows at once, and so does its end. */
    t.assisted = 1;
    CHECK(window_title_update(&t, &s) == 1);
    CHECK_STR(t.text, "Lovelock (assisted) - Mars, 12.5 Years - Paused");
    CHECK(window_title_update(&t, &s) == 0);
    t.assisted = 0;
    CHECK(window_title_update(&t, &s) == 1);
    CHECK_STR(t.text, "Lovelock - Mars, 12.5 Years - Paused");
    t.assisted = 1;
    s.timescale = 0;
    s.planet_loaded = 0;
    CHECK(window_title_update(&t, &s) == 1);
    CHECK_STR(t.text, "Lovelock");
}

static void test_icon(void)
{
    int opaque = 0;
    for (int i = 0; i < APP_ICON_SIZE * APP_ICON_SIZE; i++)
        opaque += (g_app_icon_argb[i] >> 24) == 0xFF;
    CHECK((g_app_icon_argb[0] >> 24) == 0);
    CHECK(opaque > APP_ICON_SIZE * APP_ICON_SIZE / 2);
}

#ifdef _WIN32
#include "platform/win_icon.h"

static int icon_width(HICON icon)
{
    ICONINFO info;
    BITMAP bm = { 0 };
    if (!icon || !GetIconInfo(icon, &info)) return 0;
    GetObjectA(info.hbmMask, sizeof bm, &bm);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    return (int)bm.bmWidth;
}

/* The icons that win_set_icon() loads, from a program that is not started. */
static int check_icons(const char *exe)
{
    HMODULE mod = LoadLibraryExA(exe, NULL, 0x22);  /* datafile | image resource */
    int big = icon_width(win_load_icon(mod, SM_CXICON, SM_CYICON));
    int small_icon = icon_width(win_load_icon(mod, SM_CXSMICON, SM_CYSMICON));
    int ok = mod && big == GetSystemMetrics(SM_CXICON) &&
             small_icon == GetSystemMetrics(SM_CXSMICON);
    printf("%s %s: window icons %d and %d px\n", ok ? "PASS" : "FAIL", exe, big,
           small_icon);
    return ok ? 0 : 1;
}
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    if (argc == 2) return check_icons(argv[1]);
#endif
    (void)argc;
    (void)argv;
    g_mem = (uint8_t *)calloc(1, MEM_BYTES);
    if (!g_mem) return 2;
    test_snapshot();
    test_clock();
    test_title();
    test_cp437();
    test_truncation();
    test_update();
    test_icon();
    free(g_mem);
    if (g_failures) {
        printf("host_title_test: FAILED %d of %d checks\n", g_failures, g_checks);
        return 1;
    }
    printf("host_title_test: OK (%d checks)\n", g_checks);
    return 0;
}
