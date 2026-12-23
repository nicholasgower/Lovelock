/*
 * device_volumes_test.c - the remembered volume of each output device as text.
 *
 * host-test-sources: src/recomp/host/device_volumes.c
 */
#include "host_test.h"
#include "recomp/host/device_volumes.h"
#include "recomp/audio_output.h"

#define A "{0.0.0.00000000}.{aaaa}"
#define B "{0.0.0.00000000}.{bbbb}"

static char g_out[1024];

static int get(const char *text, const char *device)
{
    int v = -1;
    return device_volumes_get(text, device, &v) ? v : -1;
}

static const char *set(const char *text, const char *device, int percent)
{
    if (!device_volumes_set(text, device, percent, g_out, sizeof g_out)) return "FULL";
    return g_out;
}

static void test_basic(void)
{
    char text[1024];
    CHECK(get("", A) == -1);
    CHECK(!strcmp(set("", A " Headphones", 80), "80 " A));
    snprintf(text, sizeof text, "%s", g_out);
    CHECK(!strcmp(set(text, B " Headphones", 5), "80 " A " | 5 " B));
    snprintf(text, sizeof text, "%s", g_out);
    CHECK(get(text, A " Old name") == 80 && get(text, B) == 5);     /* equal names */
    CHECK(get(text, "Headphones") == -1 && get(text, "") == -1);
    /* Changed again: once, and now the newest. */
    CHECK(!strcmp(set(text, A, 0), "5 " B " | 0 " A));
    CHECK(get(g_out, A) == 0);
    CHECK(!strcmp(set("", A, 400), "100 " A) && !strcmp(set("", A, -3), "0 " A));
    CHECK(!strcmp(set("", "", 50), "FULL") && !g_out[0]);
}

static void test_names(void)
{
    static const char *const names[] = { "USB | 50%", " a ", "50 percent", "%41", "|",
        "K\xC3\xB6pfe", "tab\there", "#1", "x = y", "\"q\"", "{odd", "X (#2)", "%" };
    char text[1024] = "";
    int n = (int)(sizeof names / sizeof names[0]);
    for (int i = 0; i < n; i++) {
        CHECK(device_volumes_set(text, names[i], 10 + i, g_out, sizeof g_out));
        memcpy(text, g_out, sizeof text);
        CHECKF(text[0] != ' ' && text[strlen(text) - 1] != ' ', "'%s'", text);
    }
    for (int i = 0; i < n; i++)
        CHECKF(get(text, names[i]) == 10 + i, "'%s' in '%s'", names[i], text);

    /* SDL's numbers: exact first, then the only similar one. */
    CHECK(get("30 USB", "USB (2)") == 30 && get("30 USB (3)", "USB") == 30);
    CHECK(get("30 USB | 40 USB (2)", "USB (2)") == 40);
    CHECK(get("30 USB | 40 USB (2)", "USB (3)") == -1);
    CHECK(!strcmp(set("30 USB", "USB (2)", 60), "30 USB | 60 USB (2)"));
}

static void test_damage(void)
{
    static const char *const bad[] = { "80", "80 ", "x " A, "101 " A, "-5 " A, "80" A,
        "00080 " A, "80 %4", "80 %zz", "80 %00", "|||", "80 | | " A, "\x01", " " };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECKF(get(bad[i], A) == -1, "'%s'", bad[i]);
        char text[256];
        snprintf(text, sizeof text, "7 C | %s | 9 D", bad[i]);
        CHECKF(get(text, "C") == 7 && get(text, "D") == 9, "next to '%s'", bad[i]);
    }
    char big[900];
    memset(big, 'y', sizeof big);
    memcpy(big, "50 ", 3);
    big[sizeof big - 1] = '\0';
    CHECK(get(big, "y") == -1);
    CHECK(!strcmp(set(big, "C", 7), "7 C"));
}

/* Always short enough for a prefs line; the oldest go. */
static void test_full(void)
{
    char text[1024] = "", name[AUDIO_DEVICE_NAME_MAX];
    for (int i = 0; i < 60; i++) {
        snprintf(name, sizeof name, "{0.0.0.00000000}.{00000000-0000-0000-0000-%012d} N", i);
        CHECK(device_volumes_set(text, name, i, g_out, sizeof g_out));
        memcpy(text, g_out, sizeof text);
        CHECK(strlen(text) < DEVICE_VOLUMES_MAX && get(text, name) == i);
        if (i) {
            snprintf(name, sizeof name,
                     "{0.0.0.00000000}.{00000000-0000-0000-0000-%012d}", i - 1);
            CHECK(get(text, name) == i - 1);
        }
    }
    CHECK(get(text, "{0.0.0.00000000}.{00000000-0000-0000-0000-000000000000}") == -1);
    CHECK(get(text, "{0.0.0.00000000}.{00000000-0000-0000-0000-000000000048}") == 48);
    /* The longest name there is, all of it escaped. */
    memset(name, '|', sizeof name - 1);
    name[sizeof name - 1] = '\0';
    CHECK(device_volumes_set(text, name, 3, g_out, sizeof g_out) && get(g_out, name) == 3);
    CHECK(!device_volumes_set("", name, 3, g_out, 100) && !g_out[0]);
}

int main(void)
{
    test_basic();
    test_names();
    test_damage();
    test_full();
    return ht_finish("device_volumes");
}
