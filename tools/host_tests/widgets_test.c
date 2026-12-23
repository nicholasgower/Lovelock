/*
 * widgets_test.c - surface, text, layout and widget logic.
 *
 * host-test-sources: src/recomp/host/host_widgets.c
 */
#include "contrast.h"
#include "host_test.h"
#include "recomp/host/host_widgets.h"
#include "recomp/bios_font.h"

static HwRect rect(int x, int y, int w, int h)
{
    HwRect r = { x, y, w, h };
    return r;
}

static HwView view(int w, int h, int scale)
{
    HwView v = { w, h, scale };
    return v;
}

static void begin(HwCtx *c, HwSurface *s, HwView v)
{
    CHECK(hw_surface_resize(s, v.w * v.scale, v.h * v.scale) == 0);
    hw_surface_clear(s, 0);
    hw_ctx_init(c, s, NULL, v);
}

static int lit(const HwSurface *s)
{
    int n = 0;
    for (int i = 0; i < s->w * s->h; i++) n += s->px[i] != 0;
    return n;
}

static int bits(const uint8_t *g, int n)
{
    int c = 0;
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 8; b++) c += (g[i] >> b) & 1;
    return c;
}

static void test_surface(void)
{
    HwSurface s = { 0 };
    CHECK(hw_surface_resize(&s, 0, 5) != 0);
    CHECK(hw_surface_resize(&s, HW_SURFACE_MAX_DIM + 1, 5) != 0);
    CHECK(hw_surface_resize(&s, 3, 1) == 0);
    s.px[0] = 0;
    s.px[1] = 0xFF102030u;
    s.px[2] = 0x80FF0000u;
    uint8_t rgb[9] = { 1, 2, 3, 4, 5, 6, 0, 100, 200 };
    hw_surface_composite_rgb24(&s, rgb);
    CHECK(rgb[0] == 1 && rgb[1] == 2 && rgb[2] == 3);          /* alpha 0 */
    CHECK(rgb[3] == 0x10 && rgb[4] == 0x20 && rgb[5] == 0x30); /* opaque */
    CHECK(rgb[6] == 128 && rgb[7] == 50 && rgb[8] == 100);     /* half */
    uint32_t pm[3];
    hw_surface_premultiply(&s, pm);
    CHECK(pm[0] == 0 && pm[1] == 0xFF102030u && pm[2] == 0x80800000u);

    /* Drawing translucent layers then compositing equals blending each layer
     * onto the image, give or take rounding. */
    HwCtx c;
    begin(&c, &s, view(4, 4, 1));
    hw_fill(&c, rect(0, 0, 4, 4), 0x8C000000u);
    hw_fill(&c, rect(0, 0, 4, 4), 0xF4121628u);
    uint8_t img[48];
    memset(img, 200, sizeof img);
    hw_surface_composite_rgb24(&s, img);
    double want = 200.0 * (1 - 0x8C / 255.0) * (1 - 0xF4 / 255.0) +
                  0x12 * (0xF4 / 255.0);
    CHECK(fabs(img[0] - want) <= 1.5);

    /* A blend over mixed pixels must not reuse a stale result. */
    hw_surface_clear(&s, 0xFF000000u);
    s.px[1] = 0xFFFFFFFFu;
    hw_fill(&c, rect(0, 0, 4, 1), 0x80FF0000u);
    CHECK(s.px[0] == s.px[2] && s.px[0] != s.px[1]);
    hw_surface_free(&s);
    CHECK(s.px == NULL && s.w == 0);
}

static void test_scale_and_clip(void)
{
    CHECK(hw_auto_scale(640, 350, 0) == 1);
    CHECK(hw_auto_scale(320, 200, 0) == 1);
    CHECK(hw_auto_scale(1280, 700, 0) == 2);
    CHECK(hw_auto_scale(1920, 1050, 0) == 3);
    CHECK(hw_auto_scale(1920, 1080, 0) == 3);
    CHECK(hw_auto_scale(2040, 650, 0) == 1);
    CHECK(hw_auto_scale(3840, 2160, 0) == 6);
    CHECK(hw_auto_scale(1, 1, 0) == 1);
    CHECK(hw_auto_scale(1280, 700, 9) == 3);    /* keeps 320x200 */
    CHECK(hw_auto_scale(1280, 700, 1) == 1);

    /* Integer scaling is exact: every pixel of a 3x drawing equals the pixel
     * of the 1x drawing it came from. */
    HwSurface a = { 0 }, b = { 0 };
    HwCtx c1, c3;
    begin(&c1, &a, view(120, 60, 1));
    begin(&c3, &b, view(120, 60, 3));
    HwCtx *cs[2] = { &c1, &c3 };
    for (int i = 0; i < 2; i++) {
        hw_panel(cs[i], rect(3, 4, 100, 50));
        hw_button(cs[i], rect(8, 8, 60, 18), "Go \xC3\xA9", HW_FOCUSED);
        hw_text(cs[i], 8, 30, HW_FONT_14, "Scale", -1, 0xFFFFFFFFu);
    }
    int same = 1;
    for (int y = 0; y < b.h; y++)
        for (int x = 0; x < b.w; x++)
            if (b.px[y * b.w + x] != a.px[(y / 3) * a.w + x / 3]) same = 0;
    CHECK(same);

    /* Clips nest, restore, and bound every primitive. */
    begin(&c1, &a, view(40, 40, 1));
    hw_clip_push(&c1, rect(10, 10, 20, 20));
    hw_clip_push(&c1, rect(0, 0, 15, 15));
    hw_fill(&c1, rect(-5, -5, 100, 100), 0xFFFFFFFFu);
    CHECK(lit(&a) == 25);
    CHECK(a.px[10 * 40 + 10] != 0 && a.px[9 * 40 + 10] == 0);
    hw_clip_pop(&c1);
    hw_surface_clear(&a, 0);
    hw_text(&c1, 6, 6, HW_FONT_16, "\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88",
            -1, 0xFFFFFFFFu);
    CHECK(lit(&a) == 20 * 12);
    hw_clip_pop(&c1);
    hw_clip_pop(&c1);                           /* unbalanced pop is safe */
    CHECK(c1.clip.w == 40 && c1.clip.h == 40);
    for (int i = 0; i < HW_CLIP_DEPTH + 4; i++)
        hw_clip_push(&c1, rect(0, 0, 40 - i, 40));
    for (int i = 0; i < HW_CLIP_DEPTH + 4; i++) hw_clip_pop(&c1);
    CHECK(c1.clip.w == 40 && c1.clip_n == 0);

    /* The dim wash covers the remainder pixels of an uneven client. */
    CHECK(hw_surface_resize(&a, 1285, 703) == 0);
    hw_surface_clear(&a, 0);
    hw_ctx_init(&c1, &a, NULL, hw_view_for_client(1285, 703, 0));
    CHECK(c1.view.scale == 2 && c1.view.w == 642 && c1.view.h == 351);
    hw_dim(&c1);
    CHECK(lit(&a) == 1285 * 703);
    hw_surface_free(&a);
    hw_surface_free(&b);
}

static void test_utf8(void)
{
    const char *s = "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";
    CHECK(hw_utf8_next(&s) == 'A');
    CHECK(hw_utf8_next(&s) == 0xE9);
    CHECK(hw_utf8_next(&s) == 0x20AC);
    CHECK(hw_utf8_next(&s) == 0x1F600);
    const char *end = s;
    CHECK(hw_utf8_next(&s) == 0 && s == end);

    /* Stray, truncated, overlong, surrogate and out-of-range input always
     * makes progress and never reads past the terminator. */
    static const char *const bad[] = {
        "\x80", "\xC3", "\xE2\x82", "\xF0\x9F\x98", "\xC0\xAF",
        "\xE0\x80\x80", "\xED\xA0\x80", "\xF5\x80\x80\x80", "\xFF"
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        size_t n = strlen(bad[i]);
        const char *p = bad[i];
        uint32_t first = hw_utf8_next(&p);
        CHECKF(first == 0xFFFD && p == bad[i] + 1, "malformed case %d", (int)i);
        while (hw_utf8_next(&p)) CHECK(p <= bad[i] + n);
        CHECK(p == bad[i] + n);
    }
    s = "\xC3" "A";
    CHECK(hw_utf8_next(&s) == 0xFFFD && hw_utf8_next(&s) == 'A');

    static const uint32_t cps[] = { 'A', 0x7F, 0x80, 0x7FF, 0x800, 0xFFFF,
                                    0x10000, 0x10FFFF };
    for (size_t i = 0; i < sizeof cps / sizeof cps[0]; i++) {
        char buf[5] = { 0 };
        const char *p = buf;
        CHECK(hw_utf8_encode(cps[i], buf, 4) > 0);
        CHECKF(hw_utf8_next(&p) == cps[i], "round trip U+%04X", (unsigned)cps[i]);
    }
    char buf[4];
    CHECK(hw_utf8_encode(0xD800, buf, 4) == 0);
    CHECK(hw_utf8_encode(0x110000, buf, 4) == 0);
    CHECK(hw_utf8_encode(0x20AC, buf, 2) == 0);
}

static void test_glyphs(void)
{
    CHECK(hw_glyph_index('A') == 'A');
    CHECK(hw_glyph_index('?') == '?');
    CHECK(hw_glyph_index(0xE9) == 0x82);        /* e acute */
    CHECK(hw_glyph_index(0xC0) == 'A');         /* not in CP437: base letter */
    CHECK(hw_glyph_index(0xA0) == ' ');
    CHECK(hw_glyph_index(0x2019) == '\'');
    CHECK(hw_glyph_index(0x2014) == '-');
    CHECK(hw_glyph_index(0x2192) == 0x1A);
    CHECK(hw_glyph_index(0x25BC) == 0x1F);
    CHECK(hw_glyph_index(0x2022) == 0x07);
    CHECK(hw_glyph_index(0xB7) == 0xFA);
    CHECK(hw_glyph_index(0x2591) == 0xB0);
    CHECK(hw_glyph_index(0x2026) == HW_GLYPH_ELLIPSIS);
    CHECK(hw_glyph_index(0x0301) == HW_GLYPH_NONE);
    CHECK(hw_glyph_index(0x20AC) == HW_GLYPH_MISSING);
    CHECK(hw_glyph_index(0x4E2D) == HW_GLYPH_MISSING);
    CHECK(hw_glyph_index(0xFFFD) == HW_GLYPH_MISSING);

    /* Every CP437 byte converts to UTF-8 and back to the same glyph. */
    for (int b = 1; b < 256; b++) {
        if (b == '\t' || b == '\n' || b == '\r') continue;
        char in[2] = { (char)b, 0 }, out[8];
        const char *p = out;
        CHECK(hw_cp437_to_utf8(in, out, sizeof out) > 0);
        int g = hw_glyph_index(hw_utf8_next(&p));
        CHECKF(g == (b == 0xFF ? ' ' : b), "CP437 byte %02X -> glyph %d", b, g);
    }
    char small[4];
    CHECK(hw_cp437_to_utf8("a\x82\x82", small, sizeof small) == 3);
    CHECK(strcmp(small, "a\xC3\xA9") == 0);     /* no split sequence */

    /* Glyph pixels come from the matching BIOS font. */
    HwSurface s = { 0 };
    HwCtx c;
    begin(&c, &s, view(8, 16, 1));
    hw_text(&c, 0, 0, HW_FONT_16, "\xC3\xA9", -1, 0xFFFFFFFFu);
    CHECK(lit(&s) == bits(bios_font_8x16 + 0x82 * 16, 16));
    hw_surface_clear(&s, 0);
    hw_text(&c, 0, 0, HW_FONT_14, "W", -1, 0xFFFFFFFFu);
    CHECK(lit(&s) == bits(bios_font_8x14 + 'W' * 14, 14));
    hw_surface_clear(&s, 0);
    hw_text(&c, 0, 0, HW_FONT_8, "W", -1, 0xFFFFFFFFu);
    CHECK(lit(&s) == bits(bios_font_8x8 + 'W' * 8, 8));
    /* The fallback is a hollow box in every font. */
    static const HwFont fonts[3] = { HW_FONT_8, HW_FONT_14, HW_FONT_16 };
    for (int i = 0; i < 3; i++) {
        hw_surface_clear(&s, 0);
        CHECK(hw_text(&c, 0, 0, fonts[i], "\xE4\xB8\xAD", -1, 0xFFFFFFFFu) == 1);
        CHECK(lit(&s) > 12 && s.px[4 * 8 + 1] && !s.px[4 * 8 + 3]);
    }
    hw_surface_free(&s);
}

static void lines_are(const char *text, int cols, const char *want)
{
    char got[256] = "";
    HwLine l;
    const char *p = text;
    while (hw_text_next_line(&p, cols, &l)) {
        size_t n = strlen(got);
        snprintf(got + n, sizeof got - n, "%.*s|", (int)l.bytes, l.start);
        CHECKF(l.cols <= (cols > 1 ? cols : 1), "line of '%s' is %d > %d cols", text, l.cols, cols);
    }
    CHECKF(strcmp(got, want) == 0, "wrap '%s' at %d: got '%s' want '%s'",
           text, cols, got, want);
}

static void test_wrap(void)
{
    lines_are("", 10, "");
    lines_are("one", 10, "one|");
    lines_are("one two three", 7, "one two|three|");
    lines_are("one two three", 8, "one two|three|");
    lines_are("one  two", 3, "one|two|");
    lines_are("aaaa bb", 4, "aaaa|bb|");
    lines_are("abcdefghij kl", 4, "abcd|efgh|ij|kl|");
    lines_are("a\nb\n\nc", 10, "a|b||c|");
    lines_are("caf\xC3\xA9 cr\xC3\xA8me", 5, "caf\xC3\xA9|cr\xC3\xA8me|");
    lines_are("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 2,
              "\xC3\xA9\xC3\xA9|\xC3\xA9\xC3\xA9|\xC3\xA9|");
    lines_are("a\xC2\xA0" "b c", 3, "a\xC2\xA0" "b|c|");   /* no-break space */
    lines_are("e\xCC\x81" "e\xCC\x81 x", 2, "e\xCC\x81" "e\xCC\x81|x|");
    lines_are("x", 0, "x|");
    CHECK(hw_text_wrap_count("one two three", 7) == 2);

    /* Nothing is lost: joined lines hold every non-space character. */
    const char *text = "Gaia \xE2\x80\x94 na\xC3\xAFve \xE2\x9C\x93 superlongword\nend";
    for (int cols = 1; cols < 30; cols++) {
        const char *p = text;
        HwLine l;
        int seen = 0, want = 0;
        while (hw_text_next_line(&p, cols, &l))
            for (size_t i = 0; i < l.bytes; i++) seen += l.start[i] != ' ';
        for (p = text; *p; p++) want += *p != ' ' && *p != '\n';
        CHECKF(seen == want, "wrap at %d keeps all text", cols);
    }

    CHECK(hw_text_cols("caf\xC3\xA9") == 4);
    CHECK(hw_text_cols("e\xCC\x81") == 1);

    HwSurface s = { 0 };
    HwCtx c;
    begin(&c, &s, view(200, 100, 1));
    CHECK(hw_text(&c, 0, 0, HW_FONT_8, "abcdef", 4, 0xFFFFFFFFu) == 4);
    CHECK(hw_text(&c, 0, 0, HW_FONT_8, "abcd", 4, 0xFFFFFFFFu) == 4);
    CHECK(hw_text(&c, 0, 0, HW_FONT_8, "abcd", 0, 0xFFFFFFFFu) == 0);
    hw_surface_clear(&s, 0);
    CHECK(hw_text_box(&c, rect(0, 0, 40, 10), HW_FONT_8, "one two three", 2,
                      0xFFFFFFFFu) == 28);
    int below = 0;
    for (int i = 200 * 10; i < 200 * 100; i++) below += s.px[i] != 0;
    CHECK(below == 0);                          /* clipped to the box */
    hw_surface_free(&s);
}

static void test_items(void)
{
    HwItem store[4];
    HwItems it;
    hw_items_init(&it, store, 4);
    CHECK(hw_items_focus_step(&it, 1, 1) == -1);
    CHECK(hw_items_add(&it, 10, rect(0, 0, 10, 10), 0) == 0);
    CHECK(hw_items_add(&it, 20, rect(5, 5, 10, 10), HW_DISABLED) == 0);
    CHECK(hw_items_add(&it, 30, rect(8, 8, 10, 10), 0) == 0);
    CHECK(hw_items_hit(&it, 1, 1) == 10);
    CHECK(hw_items_hit(&it, 6, 6) == 10);       /* disabled is transparent */
    CHECK(hw_items_hit(&it, 9, 9) == 30);       /* last added is on top */
    CHECK(hw_items_hit(&it, 18, 18) == -1);     /* far edge is outside */
    CHECK(hw_items_focus_step(&it, 10, 1) == 30);
    CHECK(hw_items_focus_step(&it, 30, 1) == 10);
    CHECK(hw_items_focus_step(&it, 10, -1) == 30);
    CHECK(hw_items_focus_step(&it, -1, 1) == 10);
    CHECK(hw_items_focus_step(&it, -1, -1) == 30);
    CHECK(hw_items_add(&it, 40, rect(0, 0, 1, 1), 0) == 0);
    CHECK(hw_items_add(&it, 50, rect(0, 0, 1, 1), 0) == -1);
}

static HwMouse mouse(HwMouseType t, int x, int y, int wheel)
{
    HwMouse m = { t, x, y, 0, wheel };
    return m;
}

static void test_scroll_and_list(void)
{
    HwScroll sc = { 0 };
    HwRect area = rect(0, 0, 108, 100), track = rect(100, 0, 8, 100);
    hw_scroll_set(&sc, 80, 100);
    CHECK(!hw_scroll_needed(&sc));
    HwMouse m = mouse(HW_MOUSE_WHEEL, 5, 5, -1);
    CHECK(!hw_scroll_mouse(&sc, area, track, &m, 10));
    hw_scroll_set(&sc, 400, 100);
    CHECK(hw_scroll_mouse(&sc, area, track, &m, 10) && sc.offset == 10);
    m = mouse(HW_MOUSE_WHEEL, 200, 5, -1);
    CHECK(!hw_scroll_mouse(&sc, area, track, &m, 10));
    hw_scroll_to(&sc, 9999);
    CHECK(sc.offset == 300);
    HwRect th = hw_scroll_thumb(&sc, track);
    CHECK(th.h == 25 && th.y + th.h == 100);
    hw_scroll_to(&sc, -5);
    CHECK(sc.offset == 0);
    /* Drag the thumb to the end, then release outside. */
    m = mouse(HW_MOUSE_DOWN, 104, 5, 0);
    CHECK(hw_scroll_mouse(&sc, area, track, &m, 10) && sc.dragging);
    m = mouse(HW_MOUSE_MOVE, 500, 80, 0);
    CHECK(hw_scroll_mouse(&sc, area, track, &m, 10) && sc.offset == 300);
    m = mouse(HW_MOUSE_UP, 500, 80, 0);
    CHECK(hw_scroll_mouse(&sc, area, track, &m, 10) && !sc.dragging);
    m = mouse(HW_MOUSE_MOVE, 104, 5, 0);
    CHECK(!hw_scroll_mouse(&sc, area, track, &m, 10) && sc.offset == 300);
    m = mouse(HW_MOUSE_DOWN, 104, 5, 0);        /* track above the thumb */
    CHECK(hw_scroll_mouse(&sc, area, track, &m, 10) && sc.offset == 200);
    CHECK(hw_scroll_key(&sc, HOST_UI_KEY_HOME, 10) && sc.offset == 0);
    CHECK(hw_scroll_key(&sc, HOST_UI_KEY_PAGE_DOWN, 10) && sc.offset == 90);
    CHECK(hw_scroll_key(&sc, HOST_UI_KEY_END, 10) && sc.offset == 300);
    CHECK(!hw_scroll_key(&sc, HOST_UI_KEY_ENTER, 10));

    HwList l;
    memset(&l, 0, sizeof l);
    hw_list_layout(&l, rect(10, 20, 100, 50), 20, 10);
    HwRect r;
    CHECK(hw_list_row(&l, 0, &r) && r.y == 20 && r.h == 9);
    CHECK(r.x + r.w <= 110 - HW_SCROLLBAR_W);
    CHECK(!hw_list_row(&l, 5, &r) && !hw_list_row(&l, 20, &r));
    CHECK(hw_list_hit(&l, 15, 25) == 0);
    CHECK(hw_list_hit(&l, 15, 29) == -1);       /* gap between rows */
    CHECK(hw_list_hit(&l, 15, 70) == -1);       /* below the region */
    int sel = 0;
    CHECK(hw_list_key(&l, &sel, HOST_UI_KEY_UP) && sel == 19);
    CHECK(hw_list_row(&l, 19, &r) && r.y == 60);
    CHECK(hw_list_key(&l, &sel, HOST_UI_KEY_DOWN) && sel == 0);
    CHECK(l.scroll.offset == 0);
    CHECK(hw_list_key(&l, &sel, HOST_UI_KEY_PAGE_DOWN) && sel == 4);
    CHECK(hw_list_key(&l, &sel, HOST_UI_KEY_PAGE_DOWN) && sel == 8);
    CHECK(hw_list_row(&l, 8, &r) && hw_list_hit(&l, r.x + 1, r.y + 1) == 8);
    CHECK(hw_list_key(&l, &sel, HOST_UI_KEY_END) && sel == 19);
    CHECK(hw_list_key(&l, &sel, HOST_UI_KEY_PAGE_DOWN) && sel == 19);
    CHECK(!hw_list_key(&l, &sel, HOST_UI_KEY_LEFT));
    hw_list_layout(&l, rect(10, 20, 100, 50), 3, 10);   /* shrank */
    CHECK(l.scroll.offset == 0 && hw_list_row(&l, 0, &r) && r.w == 100);
}

static void test_tabs(void)
{
    static const char *const tabs[] = { "Video", "Audio", "Clavier \xC3\xA9" };
    HwRect strip = rect(5, 5, 300, HW_TAB_H);
    HwRect a = hw_tab_rect(strip, tabs, 3, 0), b = hw_tab_rect(strip, tabs, 3, 1);
    HwRect c = hw_tab_rect(strip, tabs, 3, 2);
    CHECK(a.x == 5 && a.w == 5 * 8 + 16 && b.x == a.x + a.w + 2);
    CHECK(c.w == 9 * 8 + 16);
    CHECK(hw_tabs_hit(strip, tabs, 3, a.x + 1, 10) == 0);
    CHECK(hw_tabs_hit(strip, tabs, 3, b.x + 1, 10) == 1);
    CHECK(hw_tabs_hit(strip, tabs, 3, a.x + a.w, 10) == -1);
    CHECK(hw_tabs_step(2, 3, 1) == 0 && hw_tabs_step(0, 3, -1) == 2);
    HwSurface s = { 0 };
    HwCtx ctx;
    begin(&ctx, &s, view(310, 30, 1));
    hw_tabs_draw(&ctx, strip, tabs, 3, 1, 0, HW_FOCUSED);
    CHECK(s.px[(b.y + b.h - 1) * 310 + b.x + 20] ==
          hw_color(&ctx, HW_COL_BUTTON_BORDER_FOCUS));
    hw_surface_free(&s);
}

static void test_field(void)
{
    char buf[8] = "ab";
    HwTextField f;
    hw_field_init(&f, buf, sizeof buf, 0);
    CHECK(f.len == 2 && f.cursor == 2);
    CHECK(hw_field_char(&f, 0xE9) && strcmp(buf, "ab\xC3\xA9") == 0);
    CHECK(hw_field_key(&f, HOST_UI_KEY_LEFT, 0, NULL) && f.cursor == 2);
    CHECK(hw_field_char(&f, 'x') && strcmp(buf, "abx\xC3\xA9") == 0);
    CHECK(hw_field_char(&f, 'y') && hw_field_char(&f, 'z'));
    CHECK(f.len == 7 && !hw_field_char(&f, '!'));       /* full */
    CHECK(!hw_field_char(&f, '\n') && !hw_field_char(&f, 0x7F));
    CHECK(hw_field_key(&f, HOST_UI_KEY_DELETE, 0, NULL) && strcmp(buf, "abxyz") == 0);
    CHECK(hw_field_key(&f, HOST_UI_KEY_HOME, 0, NULL));
    CHECK(hw_field_key(&f, HOST_UI_KEY_BACKSPACE, 0, NULL) && f.len == 5);
    CHECK(hw_field_key(&f, HOST_UI_KEY_DELETE, 0, NULL) && strcmp(buf, "bxyz") == 0);
    CHECK(hw_field_key(&f, HOST_UI_KEY_END, 0, NULL) && f.cursor == 4);
    CHECK(hw_field_key(&f, HOST_UI_KEY_BACKSPACE, 0, NULL) && strcmp(buf, "bxy") == 0);
    CHECK(!hw_field_key(&f, HOST_UI_KEY_ENTER, 0, NULL));
    hw_field_init(&f, buf, sizeof buf, 1);
    CHECK(!hw_field_char(&f, 0xE9) && hw_field_char(&f, 'q'));

    /* Long text scrolls so the caret stays visible at both ends. */
    char big[64];
    snprintf(big, sizeof big, "%s", "0123456789012345678901234567890123456789");
    hw_field_init(&f, big, sizeof big, 0);
    HwSurface s = { 0 };
    HwCtx c;
    begin(&c, &s, view(100, 20, 1));
    hw_field_draw(&c, rect(0, 0, 100, 20), &f, HW_FOCUSED);
    CHECK(f.first_col == 40 - 11 + 1);
    hw_field_key(&f, HOST_UI_KEY_HOME, 0, NULL);
    hw_field_draw(&c, rect(0, 0, 100, 20), &f, HW_FOCUSED);
    CHECK(f.first_col == 0);
    hw_surface_free(&s);
}

static void test_tooltip(void)
{
    HwView v = view(320, 200, 1);
    const char *t = "A longer explanation that needs more than one line";
    static const int at[][2] = { {0, 0}, {300, 0}, {300, 190}, {0, 190}, {150, 90} };
    for (int i = 0; i < 5; i++) {
        HwRect a = rect(at[i][0], at[i][1], 20, 10);
        HwRect r = hw_tooltip_rect(v, a, t, 24);
        HwRect over = hw_rect_intersect(a, r);
        CHECKF(r.x >= 0 && r.y >= 0 && r.x + r.w <= 320 && r.y + r.h <= 200,
               "tooltip %d inside the view", i);
        CHECKF(over.w == 0 || over.h == 0, "tooltip %d clear of its anchor", i);
    }
    HwRect r = hw_tooltip_rect(view(60, 300, 1), rect(0, 0, 5, 5), t, 40);
    CHECK(r.w <= 60);
}

static void test_contrast(void)
{
    /* WCAG AA for normal text: 4.5:1 on every background it appears on. */
    static const struct { HwColor text, back; } pair[] = {
        { HW_COL_TITLE, HW_COL_PANEL }, { HW_COL_TEXT, HW_COL_PANEL },
        { HW_COL_TEXT_MUTED, HW_COL_PANEL }, { HW_COL_TEXT_DISABLED, HW_COL_PANEL },
        { HW_COL_TEXT_VALUE, HW_COL_PANEL }, { HW_COL_TEXT_ACTION, HW_COL_PANEL },
        { HW_COL_TEXT_WARN, HW_COL_PANEL }, { HW_COL_TEXT_ERROR, HW_COL_PANEL },
        { HW_COL_TEXT_OK, HW_COL_PANEL },
        { HW_COL_TEXT_SELECTED, HW_COL_SELECTION },
        { HW_COL_TEXT_SELECTED_DISABLED, HW_COL_SELECTION },
        { HW_COL_TEXT_VALUE, HW_COL_SELECTION },
        { HW_COL_TEXT_WARN, HW_COL_SELECTION },
        { HW_COL_TEXT_DISABLED, HW_COL_HOVER },
        { HW_COL_TEXT_MUTED, HW_COL_HOVER },
        { HW_COL_TEXT_SELECTED, HW_COL_BUTTON },
        { HW_COL_TEXT_SELECTED, HW_COL_BUTTON_FOCUS },
        { HW_COL_TEXT_DISABLED, HW_COL_BUTTON_DISABLED },
        { HW_COL_TEXT_SELECTED, HW_COL_FIELD }, { HW_COL_TEXT, HW_COL_TOOLTIP },
        { HW_COL_SERIES_1, HW_COL_PANEL }, { HW_COL_SERIES_2, HW_COL_PANEL },
        { HW_COL_SERIES_3, HW_COL_PANEL }, { HW_COL_SERIES_4, HW_COL_PANEL },
        { HW_COL_SERIES_5, HW_COL_PANEL }, { HW_COL_SERIES_6, HW_COL_PANEL },
        { HW_COL_SERIES_7, HW_COL_PANEL }, { HW_COL_SERIES_8, HW_COL_PANEL },
    };
    /* AA for parts of a control: 3:1 for the marks that show where it is. */
    static const struct { HwColor text, back; } mark[] = {
        { HW_COL_PANEL_BORDER, HW_COL_PANEL }, { HW_COL_SELECTION_BORDER, HW_COL_PANEL },
        { HW_COL_BUTTON_BORDER, HW_COL_PANEL }, { HW_COL_BUTTON_BORDER_FOCUS, HW_COL_PANEL },
        { HW_COL_BUTTON_BORDER_FOCUS, HW_COL_BUTTON_FOCUS },
        { HW_COL_SELECTION_BORDER, HW_COL_SELECTION },
        { HW_COL_FIELD_BORDER, HW_COL_FIELD }, { HW_COL_CARET, HW_COL_FIELD },
        { HW_COL_SCROLL_THUMB, HW_COL_SCROLL_TRACK }, { HW_COL_TOOLTIP_BORDER, HW_COL_PANEL },
    };
    for (int high = 0; high < 2; high++) {
        const uint32_t *col = hw_theme(high, 0)->color;
        CHECK(!memcmp(col, hw_theme(high, 1)->color, sizeof hw_theme(0, 0)->color));
        for (size_t i = 0; i < sizeof pair / sizeof pair[0]; i++) {
            double ratio = contrast(col[pair[i].text], col[pair[i].back]);
            CHECKF(ratio >= (high ? 7.0 : 4.5), "theme %d: text %d on %d is %.2f",
                   high, (int)pair[i].text, (int)pair[i].back, ratio);
        }
        for (size_t i = 0; i < sizeof mark / sizeof mark[0]; i++) {
            double ratio = contrast(col[mark[i].text], col[mark[i].back]);
            CHECKF(ratio >= 3.0, "theme %d: mark %d on %d is %.2f", high,
                   (int)mark[i].text, (int)mark[i].back, ratio);
        }
    }
    CHECK(fabs(contrast(0xFF000000u, 0xFFFFFFFFu) - 21) < 0.01);
}

static void test_themes(void)
{
    CHECK(hw_theme_default() == hw_theme(0, 0) && hw_theme(5, 9) == hw_theme(1, 1));
    CHECK(!hw_theme(0, 1)->strong_focus && hw_theme(1, 0)->strong_focus);
    /* Large text is at least twice the normal size from 640x350 on, never smaller
     * than normal, and always leaves the smallest view that pages are tested at. */
    for (int w = 200; w < 4000; w += 37)
        for (int h = 110; h < 2300; h += 41) {
            HwView n = hw_view_for_theme(hw_theme(1, 0), w, h);
            HwView v = hw_view_for_theme(hw_theme(0, 1), w, h);
            HwView was = hw_view_for_client(w, h, 0);
            int bad = memcmp(&n, &was, sizeof n) || v.scale < n.scale ||
                      (w >= 640 && h >= 350 && v.scale < 32 && v.scale < 2 * n.scale) ||
                      (v.scale > 1 && (v.w < HW_VIEW_MIN_W || v.h < HW_VIEW_MIN_H));
            if (bad) CHECKF(0, "%dx%d: %d normal, %d large", w, h, n.scale, v.scale);
        }
}

static void test_text_lines(void)
{
    HwSurface s = { 0 }, want = { 0 };
    HwCtx c;
    /* Fits: like hw_text().  Does not fit: the last line ends in an ellipsis. */
    static const struct { const char *text; int lines; const char *row[2]; } t[] = {
        { "one two", 1, { "one two" } },
        { "one two three", 1, { "one two three" } },
        { "one two three", 2, { "one two", "three" } },
        { "one two three four", 2, { "one two", "three four" } },
        { "a\nb\nc", 2, { "a", "b c" } },
        { "", 2, { "" } },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        begin(&c, &s, view(80, 40, 1));
        hw_text_lines(&c, rect(4, 4, 72, t[i].lines * 10 - 2), HW_FONT_8, t[i].text, 2,
                      0xFFFFFFFFu);
        begin(&c, &want, view(80, 40, 1));
        for (int k = 0; k < t[i].lines && t[i].row[k]; k++)
            hw_text(&c, 4, 4 + 10 * k, HW_FONT_8, t[i].row[k], 9, 0xFFFFFFFFu);
        CHECKF(!memcmp(s.px, want.px, 80 * 40 * sizeof *s.px), "lines of case %d", (int)i);
    }
    hw_surface_free(&s);
    hw_surface_free(&want);
}

static void test_buttons_and_focus(void)
{
    HwRect r[3];
    const char *even[] = { "One", "Two", "Three" }, *wide[] = { "Play test tone", NULL, "Back" };
    hw_button_row(rect(10, 5, 300, 12), 6, even, 3, r);
    CHECK(r[0].w == 96 && r[2].w == 96 && r[2].x == 10 + 2 * 102 && r[1].h == 12);
    hw_button_row(rect(10, 5, 200, 12), 6, wide, 3, r);
    CHECK(r[0].w >= 14 * 8 + 2 && r[2].w >= 4 * 8 + 2 && r[2].x + r[2].w <= 210);
    CHECK(r[0].x + r[0].w < r[1].x && r[1].x + r[1].w < r[2].x);

    int f = -1;
    static const int round[] = { 0, 1, 2, -1 };
    for (int i = 0; i < 4; i++) CHECK(hw_focus_key(&f, 3, HOST_UI_KEY_TAB) && f == round[i]);
    CHECK(hw_focus_key(&f, 3, HOST_UI_KEY_BACKTAB) && f == 2);
    CHECK(hw_focus_key(&f, 3, HOST_UI_KEY_RIGHT) && f == 2);
    CHECK(hw_focus_key(&f, 3, HOST_UI_KEY_LEFT) && f == 1);
    CHECK(!hw_focus_key(&f, 3, HOST_UI_KEY_DOWN));
    f = -1;
    CHECK(!hw_focus_key(&f, 3, HOST_UI_KEY_LEFT) && f == -1);

    /* The selection comes back into view when the list gets smaller. */
    HwList l;
    memset(&l, 0, sizeof l);
    hw_list_layout_at(&l, rect(0, 0, 50, 100), 20, 10, 9);
    CHECK(l.scroll.offset == 0);
    hw_list_layout_at(&l, rect(0, 0, 50, 40), 20, 10, 9);
    CHECK(l.scroll.offset == 60);
    hw_scroll_to(&l.scroll, 0);
    hw_list_layout_at(&l, rect(0, 0, 50, 40), 20, 10, 9);       /* scrolled away */
    CHECK(l.scroll.offset == 0);
}

int main(void)
{
    test_surface();
    test_scale_and_clip();
    test_utf8();
    test_glyphs();
    test_wrap();
    test_items();
    test_scroll_and_list();
    test_tabs();
    test_field();
    test_tooltip();
    test_contrast();
    test_themes();
    test_text_lines();
    test_buttons_and_focus();
    return ht_finish("host_widgets");
}
