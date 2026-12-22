/*
 * clipboard_test.c - text field selection and clipboard shortcuts.
 *
 * Uses the in-memory provider only.  host_clipboard_platform() must never be
 * called here: it is the user's real clipboard.
 *
 * host-test-sources: src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 */
#include "host_test.h"
#include "recomp/host/host_clipboard.h"
#include "recomp/host/host_text.h"

#define CTRL  HOST_UI_MOD_CTRL
#define SHIFT HOST_UI_MOD_SHIFT
#define ALT   HOST_UI_MOD_ALT

static HostClipboardMemory g_mem;
static HostClipboard g_clip;
static HwTextField g_f;
static char g_buf[16];          /* holds 15 bytes */

static void put(const char *s, size_t n) { host_clipboard_memory_set(&g_mem, s, n); }
static void puts_clip(const char *s) { put(s, strlen(s)); }

static void field(const char *text, int ascii)
{
    snprintf(g_buf, sizeof g_buf, "%s", text);
    hw_field_init(&g_f, g_buf, sizeof g_buf, ascii);
}

static int key(HostUiKey k, unsigned mods)
{
    return hw_field_key(&g_f, k, mods, &g_clip);
}

static int text_is(const char *s)
{
    return strcmp(g_buf, s) == 0 && g_f.len == strlen(s) &&
           g_f.cursor <= g_f.len && g_f.anchor <= g_f.len;
}

static int clip_is(const char *s)
{
    return g_mem.text && g_mem.len == strlen(s) && !memcmp(g_mem.text, s, g_mem.len);
}

static void test_provider(void)
{
    char *t = NULL;
    size_t n = 9;
    CHECK(host_clipboard() == NULL);
    host_clipboard_use(&g_clip);
    CHECK(host_clipboard() == &g_clip);
    host_clipboard_use(NULL);
    CHECK(g_clip.get_text(g_clip.user, &t, &n) == HOST_CLIP_EMPTY && !t && !n);
    CHECK(g_clip.set_text(g_clip.user, "abcdef", 3) == HOST_CLIP_OK);
    CHECK(g_clip.get_text(g_clip.user, &t, &n) == HOST_CLIP_OK && n == 3 &&
          !strcmp(t, "abc"));
    free(t);
    g_mem.fail = 1;
    CHECK(g_clip.get_text(g_clip.user, &t, &n) == HOST_CLIP_FAILED && !t);
    CHECK(g_clip.set_text(g_clip.user, "x", 1) == HOST_CLIP_FAILED);
    g_mem.fail = 0;
    CHECK(clip_is("abc") && g_mem.gets == 3 && g_mem.sets == 2);
}

static void test_selection(void)
{
    size_t a, b;
    field("a\xC3\xA9z", 0);
    CHECK(!hw_field_selection(&g_f, &a, &b) && a == 4);
    CHECK(key(HOST_UI_KEY_LEFT, SHIFT) && key(HOST_UI_KEY_LEFT, SHIFT));
    CHECK(hw_field_selection(&g_f, &a, &b) && a == 1 && b == 4);
    CHECK(key(HOST_UI_KEY_RIGHT, SHIFT) && hw_field_selection(&g_f, &a, &b) && a == 3);
    CHECK(key(HOST_UI_KEY_HOME, SHIFT) && hw_field_selection(&g_f, &a, &b) &&
          a == 0 && b == 4);
    CHECK(key(HOST_UI_KEY_RIGHT, 0) && g_f.cursor == 4 && g_f.anchor == 4);
    CHECK(key(HOST_UI_KEY_A, CTRL) && hw_field_selection(&g_f, &a, &b) &&
          a == 0 && b == 4);
    CHECK(key(HOST_UI_KEY_LEFT, 0) && g_f.cursor == 0 && g_f.anchor == 0);
    CHECK(key(HOST_UI_KEY_END, SHIFT) && hw_field_selection(&g_f, &a, &b) && b == 4);

    /* Typing, Backspace and Delete act on the whole selection. */
    CHECK(hw_field_char(&g_f, 'q') && text_is("q") && g_f.anchor == g_f.cursor);
    field("abcd", 0);
    key(HOST_UI_KEY_LEFT, SHIFT);
    key(HOST_UI_KEY_LEFT, SHIFT);
    CHECK(key(HOST_UI_KEY_BACKSPACE, 0) && text_is("ab"));
    key(HOST_UI_KEY_A, CTRL);
    CHECK(key(HOST_UI_KEY_DELETE, 0) && text_is("") && g_f.cursor == 0);
    CHECK(key(HOST_UI_KEY_BACKSPACE, 0) && key(HOST_UI_KEY_DELETE, 0) && text_is(""));

    /* A rejected character keeps the selection. */
    field("abc", 1);
    key(HOST_UI_KEY_A, CTRL);
    CHECK(!hw_field_char(&g_f, 0xE9) && text_is("abc") &&
          hw_field_selection(&g_f, &a, &b) && b == 3);
    CHECK(g_f.note == HW_FIELD_NOTE_REJECTED);
    CHECK(hw_field_char(&g_f, 'x') && text_is("x") && g_f.note == HW_FIELD_NOTE_NONE);
}

static void test_shortcuts(void)
{
    puts_clip("old");
    field("hello", 0);
    /* Copy or cut without a selection leaves the clipboard alone. */
    g_mem.sets = 0;
    CHECK(key(HOST_UI_KEY_C, CTRL) && key(HOST_UI_KEY_X, CTRL) &&
          text_is("hello") && g_mem.sets == 0 && clip_is("old"));
    key(HOST_UI_KEY_LEFT, SHIFT);
    key(HOST_UI_KEY_LEFT, SHIFT);
    CHECK(key(HOST_UI_KEY_C, CTRL) && clip_is("lo") && text_is("hello"));
    CHECK(key(HOST_UI_KEY_X, CTRL) && clip_is("lo") && text_is("hel"));
    CHECK(key(HOST_UI_KEY_HOME, 0) && key(HOST_UI_KEY_V, CTRL) && text_is("lohel") &&
          g_f.cursor == 2);
    key(HOST_UI_KEY_A, CTRL);
    CHECK(key(HOST_UI_KEY_V, CTRL | SHIFT) && text_is("lo"));

    /* The older Insert/Delete forms. */
    key(HOST_UI_KEY_A, CTRL);
    puts_clip("");
    CHECK(key(HOST_UI_KEY_INSERT, CTRL) && clip_is("lo"));
    CHECK(key(HOST_UI_KEY_DELETE, SHIFT) && text_is("") && clip_is("lo"));
    CHECK(key(HOST_UI_KEY_INSERT, SHIFT) && text_is("lo"));
    CHECK(!key(HOST_UI_KEY_INSERT, 0) && text_is("lo"));

    /* AltGr (Ctrl+Alt) types letters on many layouts; it is not a shortcut. */
    static const HostUiKey k[] = { HOST_UI_KEY_A, HOST_UI_KEY_C, HOST_UI_KEY_V,
                                   HOST_UI_KEY_X };
    for (int i = 0; i < 4; i++) {
        CHECK(!key(k[i], CTRL | ALT) && !key(k[i], 0) && !key(k[i], SHIFT));
        CHECK(text_is("lo") && g_f.anchor == g_f.cursor);
    }

    /* UTF-8 survives a round trip. */
    field("\xC3\xA9\xE2\x82\xAC", 0);
    key(HOST_UI_KEY_A, CTRL);
    CHECK(key(HOST_UI_KEY_X, CTRL) && clip_is("\xC3\xA9\xE2\x82\xAC") && text_is(""));
    CHECK(key(HOST_UI_KEY_V, CTRL) && text_is("\xC3\xA9\xE2\x82\xAC") &&
          g_f.note == HW_FIELD_NOTE_NONE);
}

static void test_failures(void)
{
    size_t a, b;
    put(NULL, 0);
    field("keep", 0);
    key(HOST_UI_KEY_A, CTRL);
    CHECK(key(HOST_UI_KEY_V, CTRL) && text_is("keep") &&
          g_f.note == HW_FIELD_NOTE_CLIP_EMPTY);
    CHECK(hw_field_selection(&g_f, &a, &b) && b == 4);
    puts_clip("new");
    g_mem.fail = 1;
    CHECK(key(HOST_UI_KEY_V, CTRL) && text_is("keep") &&
          g_f.note == HW_FIELD_NOTE_CLIP_FAILED);
    CHECK(key(HOST_UI_KEY_C, CTRL) && g_f.note == HW_FIELD_NOTE_CLIP_FAILED);
    CHECK(key(HOST_UI_KEY_X, CTRL) && text_is("keep") &&       /* nothing lost */
          g_f.note == HW_FIELD_NOTE_CLIP_FAILED && hw_field_selection(&g_f, &a, &b));
    g_mem.fail = 0;
    CHECK(clip_is("new"));
    CHECK(key(HOST_UI_KEY_LEFT, 0) && g_f.note == HW_FIELD_NOTE_NONE);

    /* No provider at all. */
    key(HOST_UI_KEY_A, CTRL);
    CHECK(hw_field_key(&g_f, HOST_UI_KEY_X, CTRL, NULL) && text_is("keep") &&
          g_f.note == HW_FIELD_NOTE_CLIP_FAILED);
    CHECK(hw_field_key(&g_f, HOST_UI_KEY_V, CTRL, NULL) && text_is("keep") &&
          g_f.note == HW_FIELD_NOTE_CLIP_FAILED);

    /* Text with nothing usable in it. */
    puts_clip("\r\n\t");
    CHECK(key(HOST_UI_KEY_V, CTRL) && text_is("keep") &&
          g_f.note == HW_FIELD_NOTE_REJECTED && hw_field_selection(&g_f, &a, &b));
}

/* Pasting must give exactly what typing the same characters gives. */
static void same_as_typing(const char *name, const char *start, const char *s,
                           size_t n, int ascii, const char *want, HwFieldNote note)
{
    char typed[sizeof g_buf];
    field(start, ascii);
    int full = 0;
    for (const char *p = s; p < s + n && !full;) {
        uint32_t cp = 0;
        if (*p) cp = hw_utf8_next(&p);
        else p++;
        g_f.note = HW_FIELD_NOTE_NONE;
        hw_field_char(&g_f, cp);
        full = g_f.note == HW_FIELD_NOTE_FULL;  /* a typist stops here too */
    }
    memcpy(typed, g_buf, sizeof typed);
    CHECKF(text_is(want), "%s: typed '%s'", name, g_buf);

    put(s, n);
    field(start, ascii);
    CHECKF(key(HOST_UI_KEY_V, CTRL), "%s: consumed", name);
    CHECKF(text_is(want), "%s: pasted '%s'", name, g_buf);
    CHECKF(!strcmp(typed, g_buf), "%s: paste differs from typing", name);
    CHECKF(g_f.note == note, "%s: note %d", name, (int)g_f.note);
}

static void test_sanitizing(void)
{
#define SAME(name, start, s, ascii, want, note) \
    same_as_typing(name, start, s, sizeof(s) - 1, ascii, want, HW_FIELD_NOTE_##note)
    SAME("plain", "", "C:\\Games", 1, "C:\\Games", NONE);
    SAME("trailing newline", "", "path\r\n", 1, "path", REJECTED);
    SAME("inner newline", "", "a\nb\r\nc", 0, "abc", REJECTED);
    SAME("line separator", "", "a\xE2\x80\xA8" "b", 0, "ab", REJECTED);
    SAME("tab and controls", "", "a\tb\x01\x1B\x7F" "c", 0, "abc", REJECTED);
    SAME("C1 control", "", "a\xC2\x85" "b", 0, "ab", REJECTED);
    SAME("embedded NUL", "", "ab\0cd", 0, "abcd", REJECTED);
    SAME("only NULs", "x", "\0\0", 0, "x", REJECTED);
    SAME("exact fit", "", "123456789012345", 1, "123456789012345", NONE);
    SAME("one over", "", "1234567890123456", 1, "123456789012345", FULL);
    SAME("already full", "123456789012345", "x", 1, "123456789012345", FULL);
    SAME("newlines do not use up room", "", "1234567\n89012345\n", 1,
         "123456789012345", REJECTED);
    SAME("no split code point", "1234567890123", "\xE2\x82\xAC", 0,
         "1234567890123", FULL);
    SAME("cut before a wide code point", "12345678901", "a\xF0\x9F\x8C\x8D" "b", 0,
         "12345678901a", FULL);
    SAME("ASCII field", "", "caf\xC3\xA9 \xE2\x82\xAC!", 1, "caf !", REJECTED);
    SAME("UTF-8 field", "", "caf\xC3\xA9 \xE2\x82\xAC!", 0,
         "caf\xC3\xA9 \xE2\x82\xAC!", NONE);
    SAME("stray continuation", "", "a\x80\xBF" "b", 0, "ab", REJECTED);
    SAME("truncated sequence", "", "a\xE2\x82", 0, "a", REJECTED);
    SAME("broken sequence", "", "a\xE2\x82" "b", 0, "ab", REJECTED);
    SAME("overlong slash", "", "a\xC0\xAF" "b", 0, "ab", REJECTED);
    SAME("overlong three byte", "", "a\xE0\x80\xAF" "b", 0, "ab", REJECTED);
    SAME("encoded surrogate", "", "a\xED\xA0\x80" "b", 0, "ab", REJECTED);
    SAME("beyond Unicode", "", "a\xF4\x90\x80\x80" "b", 0, "ab", REJECTED);
    SAME("invalid lead", "", "a\xFF\xFE" "b", 0, "ab", REJECTED);
    SAME("replacement character", "", "a\xEF\xBF\xBD" "b", 0, "ab", REJECTED);
#undef SAME

    /* Room counts the selection that is about to be replaced. */
    field("123456789012345", 1);
    key(HOST_UI_KEY_A, CTRL);
    puts_clip("abcdefghijklmnopq");
    CHECK(key(HOST_UI_KEY_V, CTRL) && text_is("abcdefghijklmno") &&
          g_f.note == HW_FIELD_NOTE_FULL);

    /* A huge clipboard is cheap and stays inside the buffer. */
    size_t n = 8u << 20;
    char *big = (char *)malloc(n + 1);
    if (!big) exit(2);
    memset(big, 'z', n);
    big[n] = '\0';
    put(big, n);
    free(big);
    field("", 1);
    CHECK(key(HOST_UI_KEY_V, CTRL) && text_is("zzzzzzzzzzzzzzz"));

    /* Byte soup never leaves malformed text behind. */
    unsigned seed = 1;
    for (int round = 0; round < 300; round++) {
        char soup[40];
        for (size_t i = 0; i < sizeof soup; i++) {
            seed = seed * 1103515245u + 12345u;
            soup[i] = (char)(seed >> 16);
        }
        put(soup, sizeof soup);
        field("ab", 0);
        key(HOST_UI_KEY_LEFT, 0);
        key(HOST_UI_KEY_V, CTRL);
        const char *p = g_buf;
        int ok = g_f.len == strlen(g_buf) && g_f.len < sizeof g_buf;
        for (uint32_t cp; (cp = hw_utf8_next(&p)) != 0;)
            if (cp < 0x20 || cp == 0xFFFD) ok = 0;
        CHECKF(ok && g_buf[0] == 'a', "byte soup round %d", round);
    }
}

static void test_mouse_and_draw(void)
{
    HwSurface s = { 0 };
    HwCtx c;
    HwRect r = { 10, 0, 88, 20 };       /* ten cells from x = 14 */
    HwMouse m = { HW_MOUSE_DOWN, 14, 8, 0, 0 };
    size_t a, b;
    HwView v = { 110, 20, 1 };
    hw_surface_resize(&s, 110, 20);
    hw_surface_clear(&s, 0);
    hw_ctx_init(&c, &s, NULL, v);
    field("abcdef", 0);
    hw_field_draw(&c, r, &g_f, HW_FOCUSED);
    m.type = HW_MOUSE_MOVE;
    CHECK(!hw_field_mouse(&g_f, r, &m));        /* no drag yet */
    m.type = HW_MOUSE_DOWN;
    m.x = 5;
    CHECK(!hw_field_mouse(&g_f, r, &m));        /* outside */
    m.x = 14 + 2 * 8 + 1;
    CHECK(hw_field_mouse(&g_f, r, &m) && g_f.cursor == 2 && g_f.anchor == 2);
    m.type = HW_MOUSE_MOVE;
    m.x = 14 + 4 * 8 + 6;
    CHECK(hw_field_mouse(&g_f, r, &m) && g_f.cursor == 5 && g_f.anchor == 2);
    m.x = 5000;
    m.y = 900;
    CHECK(hw_field_mouse(&g_f, r, &m) && g_f.cursor == 6);
    m.x = -5000;
    CHECK(hw_field_mouse(&g_f, r, &m) && g_f.cursor == 0 && g_f.anchor == 2);
    m.type = HW_MOUSE_UP;
    CHECK(hw_field_mouse(&g_f, r, &m) && !g_f.dragging && !hw_field_mouse(&g_f, r, &m));
    CHECK(hw_field_selection(&g_f, &a, &b) && a == 0 && b == 2);

    /* The selection is drawn only while the field has focus. */
    uint32_t sel = hw_color(&c, HW_COL_SELECTION);
    int n[2] = { 0, 0 };
    for (int pass = 0; pass < 2; pass++) {
        hw_field_draw(&c, r, &g_f, pass ? 0 : HW_FOCUSED);
        for (int i = 0; i < 110 * 20; i++) n[pass] += s.px[i] == sel;
    }
    CHECK(n[0] > 0 && n[1] == 0);
    CHECK(s.px[8 * 110 + 14 + 3 * 8] != sel);
    hw_surface_free(&s);
}

static void test_notes(void)
{
    static const HwFieldNote all[] = {
        HW_FIELD_NOTE_REJECTED, HW_FIELD_NOTE_FULL, HW_FIELD_NOTE_CLIP_EMPTY,
        HW_FIELD_NOTE_CLIP_FAILED
    };
    field("", 1);
    CHECK(!*host_text_field_note(&g_f));
    for (int i = 0; i < 4; i++) {
        g_f.note = all[i];
        CHECK(*host_text_field_note(&g_f));
    }
}

int main(void)
{
    g_clip = host_clipboard_memory(&g_mem);
    test_provider();
    test_selection();
    test_shortcuts();
    test_failures();
    test_sanitizing();
    test_mouse_and_draw();
    test_notes();
    put(NULL, 0);
    return ht_finish("host_clipboard");
}
