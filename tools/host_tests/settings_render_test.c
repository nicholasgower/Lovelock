/*
 * settings_render_test.c - the F9 settings page at every presentation size.
 *
 * host-test-sources: src/recomp/host/host_palette.c
 * host-test-sources: src/recomp/host/device_volumes.c
 * host-test-sources: src/recomp/host_ui.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_settings.c
 */
#include "host_test.h"
#include "layout_audit.h"
#include "recomp/host/host_palette.h"
#include "recomp/host_ui.h"
#include "settings_stubs.h"

/* Native 1x, small modes, window scales 1x-3x, uneven and fullscreen clients,
 * the largest virtual canvas, 4K, and a tiny window that has to scroll. */
static const struct { int w, h, scale; } g_size[] = {
    { 640, 350, 1 }, { 320, 200, 1 }, { 1280, 700, 2 }, { 1920, 1050, 3 },
    { 640, 480, 1 }, { 1285, 703, 2 }, { 1920, 1080, 3 }, { 2560, 1440, 4 },
    { 2040, 650, 1 }, { 3840, 2160, 6 }, { 200, 110, 1 },
};
#define SIZES ((int)(sizeof g_size / sizeof g_size[0]))

static int g_opened, g_closed;
static void on_opened(void *u) { (void)u; g_opened++; }
static void on_closed(void *u) { (void)u; g_closed++; }

static HostUi g_ui;

static void start(int i, const char *prefs)
{
    HostUiHost host;
    memset(&host, 0, sizeof host);
    host.prefs_path = prefs;
    host.opened = on_opened;
    host.closed = on_closed;
    host_ui_init(&g_ui, &host);
    host_ui_set_client_size(&g_ui, g_size[i].w, g_size[i].h);
}

static uint8_t *image(int i, int seed)
{
    size_t n = (size_t)g_size[i].w * (size_t)g_size[i].h * 3;
    uint8_t *p = (uint8_t *)malloc(n);
    if (!p) exit(2);
    for (size_t k = 0; k < n; k++) p[k] = (uint8_t)(k * 7 + (size_t)seed);
    return p;
}

static void test_closed_and_open(int i)
{
    int w = g_size[i].w, h = g_size[i].h;
    size_t n = (size_t)w * (size_t)h * 3;
    uint8_t *game = image(i, 13), *f = image(i, 13);
    start(i, "none.ini");
    CHECKF(host_pages_view(&g_ui.pages).scale == g_size[i].scale,
           "%dx%d uses scale %d", w, h, g_size[i].scale);
    CHECK(host_ui_render_rgb(&g_ui, f, w, h) == 0);
    CHECKF(memcmp(f, game, n) == 0, "%dx%d closed overlay is byte-identical", w, h);

    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    static const int modes[] = { 0, 1, 2 };     /* list, edit, confirm */
    for (int m = 0; m < 3; m++) {
        if (modes[m] == 1) {
            g_ui.selected = HOST_UI_SET_KEYMAP;
            host_ui_key_event(&g_ui, HOST_UI_KEY_ENTER);
        } else if (modes[m] == 2) {
            host_ui_key_event(&g_ui, HOST_UI_KEY_ESCAPE);
            g_ui.selected = HOST_UI_ROW_RESTART;
            host_ui_key_event(&g_ui, HOST_UI_KEY_ENTER);
        }
        CHECK(g_ui.mode == modes[m]);
        memcpy(f, game, n);
        CHECK(host_ui_render_rgb(&g_ui, f, w, h) == 1);
        if (!i) layout_check(&g_ui.pages, "settings");
        CHECK(memcmp(f, game, n) != 0);
        /* Every client pixel is at least dimmed, corners included. */
        long bright = 0;
        for (int k = 0; k < 4; k++) {
            size_t at = ((k & 1) ? (size_t)w - 1 : 0) +
                        ((k & 2) ? (size_t)(h - 1) * (size_t)w : 0);
            if (game[at * 3] > 20 && f[at * 3] >= game[at * 3]) bright++;
        }
        CHECKF(bright == 0, "%dx%d mode %d dims the corners", w, h, modes[m]);
        /* Text is really there: some fully white title pixels. */
        long white = 0;
        for (size_t k = 0; k < n; k += 3)
            white += f[k] == 255 && f[k + 1] == 255 && f[k + 2] == 255;
        CHECKF(white > 40L * g_size[i].scale * g_size[i].scale,
               "%dx%d mode %d shows its title", w, h, modes[m]);
    }
    host_ui_key_event(&g_ui, HOST_UI_KEY_ESCAPE);
    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    CHECK(!host_ui_is_open(&g_ui));
    memcpy(f, game, n);
    CHECK(host_ui_render_rgb(&g_ui, f, w, h) == 0);
    CHECK(memcmp(f, game, n) == 0);
    free(f);
    free(game);
}

static int inside(HostUiRect r, int i)
{
    return r.w > 0 && r.h > 0 && r.x >= 0 && r.y >= 0 &&
           r.x + r.w <= g_size[i].w && r.y + r.h <= g_size[i].h;
}

/* The reported rects, the hit test and the highlight agree in client px. */
static void test_hits(int i)
{
    HostUiRect r;
    remove("hits.ini");
    start(i, "hits.ini");
    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    for (int row = 0; row <= HOST_UI_ROW_CLOSE; row++) {
        if (row < HOST_UI_SET_COUNT && (host_setting(row)->flags & HOST_SET_HIDDEN))
            continue;
        /* Keyboard navigation brings any row into view. */
        CHECK(settings_goto(&g_ui, row));
        if (!i) layout_check(&g_ui.pages, "settings row");
        /* Its color boxes stay clear of every name. */
        for (int k = 0; !i && row == HOST_UI_SET_PALETTE && k < HOST_PALETTE_COUNT; k++) {
            layout_check(&g_ui.pages, "color set");
            host_ui_key_event(&g_ui, HOST_UI_KEY_RIGHT);
        }
        int seen = host_ui_row_rect(&g_ui, row, &r);
        CHECKF(seen && inside(r, i), "%dx%d row %d visible", g_size[i].w,
               g_size[i].h, row);
        host_ui_mouse_move(&g_ui, r.x, r.y);
        CHECK(g_ui.hover_row == row);
        host_ui_mouse_move(&g_ui, r.x + r.w - 1, r.y + r.h - 1);
        CHECK(g_ui.hover_row == row);
        host_ui_mouse_move(&g_ui, r.x - 1, r.y);
        CHECK(g_ui.hover_row == -1);
    }

    /* Left third steps an enum back, the rest forward (row 0 is Scale). */
    CHECK(settings_goto(&g_ui, HOST_UI_SET_SCALE));
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_SET_SCALE, &r) == 1);
    host_ui_mouse_button(&g_ui, r.x + r.w - 2, r.y + 1, 0, 1);
    CHECK(g_ui.s[HOST_UI_SET_SCALE].i == 1);
    host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + 1, 0, 1);
    CHECK(g_ui.s[HOST_UI_SET_SCALE].i == 2);
    host_ui_mouse_button(&g_ui, r.x + 1, r.y + 1, 0, 1);
    CHECK(g_ui.s[HOST_UI_SET_SCALE].i == 1);
    host_ui_mouse_button(&g_ui, r.x + 1, r.y + 1, 1, 1);        /* right */
    host_ui_mouse_button(&g_ui, r.x + 1, r.y + 1, 0, 0);        /* release */
    CHECK(g_ui.s[HOST_UI_SET_SCALE].i == 1);

    /* The reset dialog has three buttons that fit side by side. */
    CHECK(settings_goto(&g_ui, HOST_UI_ROW_RESET_ALL));
    host_ui_key_event(&g_ui, HOST_UI_KEY_ENTER);
    if (!i) layout_check(&g_ui.pages, "reset question");
    HostUiRect prev = { 0, 0, 0, 0 };
    for (int k = 0; k < 3; k++) {
        CHECK(host_ui_confirm_button_rect(&g_ui, k, &r));
        CHECKF(inside(r, i) && prev.x + prev.w <= r.x, "%dx%d reset button %d",
               g_size[i].w, g_size[i].h, k);
        host_ui_mouse_move(&g_ui, r.x + r.w / 2, r.y + 1);
        CHECK(g_ui.hover_button == k);
        prev = r;
    }
    host_ui_key_event(&g_ui, HOST_UI_KEY_ESCAPE);

    /* Dialog buttons. */
    host_ui_key_event(&g_ui, HOST_UI_KEY_END);
    host_ui_key_event(&g_ui, HOST_UI_KEY_UP);
    host_ui_key_event(&g_ui, HOST_UI_KEY_ENTER);
    HostUiRect a, b;
    CHECK(host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_CANCEL, &a));
    CHECK(host_ui_confirm_button_rect(&g_ui, HOST_UI_CONFIRM_ACCEPT, &b));
    CHECK(inside(a, i) && inside(b, i) && a.x + a.w <= b.x);
    host_ui_mouse_button(&g_ui, a.x + a.w, a.y, 0, 1);          /* just off */
    CHECK(g_ui.mode == 2);
    host_ui_mouse_button(&g_ui, a.x + a.w - 1, a.y + a.h - 1, 0, 1);
    CHECK(g_ui.mode == 0 && !g_ui.restart_requested);
    host_ui_key_event(&g_ui, HOST_UI_KEY_ENTER);
    CHECK(host_ui_mouse_button(&g_ui, b.x, b.y, 0, 1) &
          HOST_UI_EVENT_RESTART_REQUESTED);
    remove("hits.ini");
}

static int row_on_tab(int row, int tab)
{
    const HostSetting *s = host_setting(row);
    if (row == HOST_UI_ROW_SHORTCUTS) return 0;     /* its page is not registered */
    return s ? (int)s->tab == tab && !(s->flags & HOST_SET_HIDDEN) :
           (row != HOST_UI_ROW_TEST_TONE && row != HOST_UI_ROW_SPEAKER_TONE) ||
           tab == HOST_TAB_AUDIO;
}

static void test_scrolling(void)
{
    int tiny = SIZES - 1;
    HostUiRect r;
    start(tiny, "none.ini");
    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    CHECK(host_ui_row_rect(&g_ui, 0, &r) == 1);
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_ROW_CLOSE, &r) == 0);
    host_ui_mouse_wheel(&g_ui, 60, 50, -10);
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_ROW_CLOSE, &r) == 1);
    CHECK(g_ui.selected == 0);                  /* wheel keeps the selection */
    CHECK(host_ui_mouse_button(&g_ui, r.x + 2, r.y + 2, 0, 1) &
          HOST_UI_EVENT_CLOSED);
    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    CHECK(host_ui_row_rect(&g_ui, 0, &r) == 1); /* reopens at the top */

    /* A tab scrolls only when it has more rows than fit: 7 at 320x200, 18 at
     * 640x350 and above. */
    for (int i = 0; i < tiny; i++) {
        start(i, "none.ini");
        host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
        for (int tab = 0; tab < HOST_TAB_COUNT; tab++) {
            CHECK(host_ui_tab_rect(&g_ui, tab, &r) == 1 && inside(r, i));
            int fit = g_size[i].h == 200 ? 7 : 18, n = 0, shown = 0;
            for (int row = 0; row < HOST_UI_ROW_COUNT; row++)
                n += row_on_tab(row, tab);
            for (int row = 0; row < HOST_UI_ROW_COUNT; row++) {
                int seen = host_ui_row_rect(&g_ui, row, &r);
                shown += seen;
                CHECKF(!seen || row_on_tab(row, tab),
                       "%dx%d tab %d row %d", g_size[i].w, g_size[i].h, tab, row);
            }
            CHECKF(n <= fit ? shown == n : shown >= fit, "%dx%d tab %d: %d of %d",
                   g_size[i].w, g_size[i].h, tab, shown, n);
            host_ui_key_event(&g_ui, HOST_UI_KEY_TAB);
        }
    }
}

static void test_edit_field(void)
{
    char prefs[] = "edit.ini", long_text[1024];
    remove(prefs);
    start(1, prefs);                            /* 320x200 */
    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    g_ui.selected = HOST_UI_SET_KEYMAP;
    host_ui_key_event(&g_ui, HOST_UI_KEY_ENTER);
    /* ASCII only: the documented F9 editing rule. */
    host_ui_char_event(&g_ui, 0xE9);
    CHECK(g_ui.edit_len == 0);
    for (int k = 0; k < 2000; k++) host_ui_char_event(&g_ui, 'a' + k % 26);
    CHECK(g_ui.edit_len == sizeof g_ui.edit_buf - 1);
    host_ui_key_event(&g_ui, HOST_UI_KEY_HOME);
    host_ui_key_event(&g_ui, HOST_UI_KEY_BACKSPACE);
    CHECK(g_ui.edit_len == sizeof g_ui.edit_buf - 1);
    host_ui_key_event(&g_ui, HOST_UI_KEY_DELETE);
    CHECK(g_ui.edit_len == sizeof g_ui.edit_buf - 2 && g_ui.edit_buf[0] == 'b');
    snprintf(long_text, sizeof long_text, "%s", g_ui.edit_buf);
    uint8_t *f = image(1, 5);
    CHECK(host_ui_render_rgb(&g_ui, f, 320, 200) == 1);
    CHECK(strcmp(long_text, g_ui.edit_buf) == 0);
    free(f);
    remove(prefs);
}

static void test_capture(void)
{
    start(0, "none.ini");
    g_opened = g_closed = 0;
    CHECK(host_ui_key_event(&g_ui, HOST_UI_KEY_UP) == HOST_UI_EVENT_IGNORED);
    CHECK(host_ui_mouse_move(&g_ui, 5, 5) == HOST_UI_EVENT_IGNORED);
    CHECK(host_ui_mouse_wheel(&g_ui, 5, 5, 1) == HOST_UI_EVENT_IGNORED);
    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    CHECK(g_opened == 1 && g_closed == 0);
    /* Every event is swallowed while open, used or not. */
    CHECK(host_ui_key_event(&g_ui, HOST_UI_KEY_DELETE) & HOST_UI_EVENT_HANDLED);
    CHECK(host_ui_char_event(&g_ui, 'q') & HOST_UI_EVENT_HANDLED);
    CHECK(host_ui_mouse_button(&g_ui, 0, 0, 1, 1) & HOST_UI_EVENT_HANDLED);
    host_ui_key_event(&g_ui, HOST_UI_KEY_F9);
    CHECK(g_opened == 1 && g_closed == 1);
    CHECK(host_ui_pages(NULL) == NULL);
}

int main(void)
{
    /* The help below the list says the same. */
    const char *const notes[] = {
        host_text("settings.restart.note", "discard uns"), "(current f", NULL };
    la_data = notes;
    for (int i = 0; i < SIZES; i++) {
        test_closed_and_open(i);
        test_hits(i);
    }
    test_scrolling();
    test_edit_field();
    test_capture();
    return ht_finish("settings_render");
}
