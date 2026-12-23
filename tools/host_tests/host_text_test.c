/*
 * host_text_test.c - languages, fallback to English, catalog files, and letters
 * the bitmap font lacks.
 *
 * host-test-sources: src/recomp/host/host_text.c src/recomp/host/host_widgets.c
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L         /* setenv */
#endif
#include "host_test.h"
#include "recomp/host/host_text.h"

static void set(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

static int is(const char *a, const char *b) { return !strcmp(a, b); }

static void test_language(void)
{
    char code[32];
    CHECK(is(host_text("save.confirm_load", "Load"), "Load"));
    CHECK(host_text_missing() == NULL);
    host_text_set_language("de");
    CHECK(is(host_text_language(), "de"));
    const char *kept = host_text("save.confirm_load", "Load");
    CHECK(is(kept, "Laden"));
    /* UTF-8, whatever the compiler makes of the source file. */
    CHECK(is(host_text("save.confirm_title", "Load %s?"), "%s laden?"));
    CHECK(is(host_text("setup.back", "Back"), "Zur\xC3\xBC" "ck"));
    CHECK(host_text_missing() == NULL);
    CHECK(is(host_text("no.such_key", "English"), "English"));
    CHECK(is(host_text_missing(), "English") && host_text_missing() == NULL);
    /* The English text has gained a value since it was translated. */
    CHECK(is(host_text("save.confirm_load", "Load %d"), "Load %d"));
    host_text_set_language("en");
    CHECK(is(host_text("save.confirm_load", "Load"), "Load") && is(kept, "Laden"));
    host_text_set_language("xx");           /* no catalog */
    CHECK(is(host_text_language(), "en"));

    static const struct { const char *system, *code; } sys[] = {
        { "de_AT.UTF-8", "de" }, { "de", "de" }, { "fr_FR", "fr" },
        { "C.UTF-8", "en" }, { "POSIX", "en" }, { "en-GB", "en" },
    };
    for (size_t i = 0; i < sizeof sys / sizeof sys[0]; i++) {
        set("SIMEARTH_SYSTEM_LANGUAGE", sys[i].system);
        host_text_system_language(code, sizeof code);
        CHECKF(is(code, sys[i].code), "%s: %s", sys[i].system, code);
        host_text_set_language("auto");
        CHECK(is(host_text_language(), is(code, "de") ? "de" : "en"));
    }
    set("SIMEARTH_SYSTEM_LANGUAGE", "");
    set("SIMEARTH_HEADLESS", "1");
    host_text_system_language(code, sizeof code);
    CHECK(is(code, "en"));
    set("SIMEARTH_HEADLESS", "0");          /* depends on the computer */
    host_text_system_language(code, sizeof code);
    CHECK(code[0] >= 'a' && code[0] <= 'z');
}

static void test_compatible(void)
{
    static const struct { const char *a, *b; int ok; } c[] = {
        { "Saved %s", "%s gespeichert", 1 }, { "%s: %d", "%d: %s", 0 },
        { "Saved %s", "Gespeichert", 0 }, { "Saved", "%s", 0 },
        { "%ld", "%d", 0 }, { "%.150s", "%.150s!", 1 }, { "%%", "%%", 1 },
        { "150% or more", "ab 150%", 1 },
        /* A space is a flag: these would read an argument that is not there. */
        { "All of it", "100 % der Karte", 0 }, { "All of it", "100 % von allem", 0 },
        { "150% or more", "150 % der Karte", 0 }, { "Up to 5%", "Bis 5 % scharf", 0 },
        { "%s: all", "%s: 100 % der Karte", 0 }, { "50% of %d", "von %d 50%", 0 },
        { "%d%% done", "%d%% fertig", 1 }, { "%d%% done", "%d % fertig", 0 },
        /* Neither may a format have a lone %, or one that this check does not know. */
        { "All", "Alle %", 0 }, { "All", "%!", 0 }, { "%s", "%1$s", 0 }, { "All", "%I64d", 0 },
        { "%d", "%d %", 0 }, { "All", "%", 0 }, { "", "%d", 0 },
        { "({pause}) now {x}", "jetzt {x} ({pause})", 1 }, { "{a}", "{b}", 0 },
        { "{a} %d", "%d {a}", 1 }, { "{a}", "{a} {a}", 0 }, { "", "", 1 },
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++)
        CHECKF(host_text_compatible(c[i].a, c[i].b) == c[i].ok, "\"%s\", \"%s\"", c[i].a,
               c[i].b);
}

static void test_file(void)
{
    FILE *f = fopen("test.txt", "wb");
    CHECK(f != NULL);
    if (!f) return;
    fputs("// English: \"Load\"\r\nT(\"save.confirm_load\", \"L\xC3\xA4" "d \\\"%s\\\"\\n\\\\\")\r\n"
          "T(\"save.saved\", \"Bad %d\")\nT(\"broken, \"x\")\nT(\"empty.one\", \"\")\n"
          "T(\"a.format\", \"100 % der Karte\")\nT(\"last.one\", \"end\")", f);
    fclose(f);
    CHECK(host_text_load("missing.txt") == -1);
    CHECK(host_text_load("test.txt") == 5);
    CHECK(is(host_text_language(), "file"));
    CHECK(is(host_text("save.confirm_load", "Load %s"), "L\xC3\xA4" "d \"%s\"\n\\"));
    CHECK(is(host_text("save.saved", "Saved: %s"), "Saved: %s"));
    CHECK(is(host_text("a.format", "The whole map"), "The whole map"));
    CHECK(is(host_text("empty.one", "One"), "One"));
    CHECK(is(host_text("last.one", "x"), "end"));
    host_text_set_language("en");           /* the file wins */
    CHECK(is(host_text("last.one", "x"), "end"));
}

/* Cells with something drawn in them. */
static int inked(const char *text, HwFont font)
{
    HwSurface s = { 0 };
    HwCtx c;
    int n = 0, cols = hw_text_cols(text);
    hw_surface_resize(&s, 160, 32);
    memset(s.px, 0, (size_t)(s.w * s.h) * 4);
    hw_ctx_init(&c, &s, NULL, hw_view_for_client(160, 32, 1));
    hw_text(&c, 0, 0, font, text, 20, 0xFFFFFFFFu);
    for (int i = 0; i < cols; i++) {
        int ink = 0;
        for (int y = 0; y < (int)font; y++)
            for (int x = 0; x < 8; x++) ink |= s.px[y * s.w + i * 8 + x] != 0;
        n += ink;
    }
    hw_surface_free(&s);
    return n;
}

static void test_glyphs(void)
{
    /* Latin accents have a glyph or their base letter. */
    for (uint32_t cp = 0xC0; cp <= 0xFF; cp++)
        CHECKF(hw_glyph_index(cp) >= 0, "U+%04X", (unsigned)cp);
    CHECK(hw_glyph_index(0xE4) == 0x84 && hw_glyph_index(0xDF) == 0xE1);
    CHECK(hw_glyph_index(0xC8) == 'E');
    /* Everything else shows as a box: Polish, Greek, Cyrillic, Chinese. */
    static const char *const other[] = { "\xC5\x82", "\xCF\x88", "\xD0\x96",
                                         "\xE4\xB8\xAD" };
    static const HwFont fonts[] = { HW_FONT_8, HW_FONT_14, HW_FONT_16 };
    for (int i = 0; i < 4; i++) {
        const char *p = other[i];
        CHECK(hw_glyph_index(hw_utf8_next(&p)) == HW_GLYPH_MISSING);
        CHECK(hw_text_cols(other[i]) == 1);
        for (int k = 0; k < 3; k++) CHECK(inked(other[i], fonts[k]) == 1);
    }
    CHECK(inked("a\xE4\xB8\xAD" "b", HW_FONT_14) == 3);
}

int main(void)
{
    test_language();
    test_compatible();
    test_glyphs();
    test_file();                /* last: a file stays in use */
    return ht_finish("host_text_test");
}
