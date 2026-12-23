/*
 * pages_test.c - overlay page registry: stacking, routing and redraws.
 *
 * host-test-sources: src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c
 */
#include "host_test.h"
#include "recomp/host/host_pages.h"

struct Page {
    char log[512];
    int take;                   /* result returned by input callbacks */
    uint32_t color;
    HwMouse last;
    HostPages *reopen;          /* invalidate from render when set */
};

static void note(struct Page *p, const char *s)
{
    size_t n = strlen(p->log);
    snprintf(p->log + n, sizeof p->log - n, "%s ", s);
}

static void on_open(void *u) { note((struct Page *)u, "open"); }
static void on_close(void *u) { note((struct Page *)u, "close"); }
static void on_render(void *u, HwCtx *c)
{
    struct Page *p = (struct Page *)u;
    HwRect r = { 0, 0, 10, 10 };
    note(p, "render");
    hw_fill(c, r, p->color);
    if (p->reopen) host_pages_invalidate(p->reopen);
}
static unsigned g_mods;
static int on_key(void *u, HostUiKey k, unsigned mods, HwView v)
{
    (void)k; (void)v;
    g_mods = mods;
    note((struct Page *)u, "key");
    return ((struct Page *)u)->take;
}
static int on_char(void *u, uint32_t cp)
{
    (void)cp;
    note((struct Page *)u, "char");
    return ((struct Page *)u)->take;
}
static int on_mouse(void *u, const HwMouse *m, HwView v)
{
    struct Page *p = (struct Page *)u;
    (void)v;
    p->last = *m;
    note(p, m->type == HW_MOUSE_DOWN ? "down" : m->type == HW_MOUSE_UP ? "up" :
            m->type == HW_MOUSE_WHEEL ? "wheel" : "move");
    return p->take;
}

#define DEF(id, layer) { id, layer, on_open, on_close, on_render, on_key, \
                         on_char, on_mouse }
static const HostPageDef g_a = DEF("a", HOST_PAGE_MODAL);
static const HostPageDef g_b = DEF("b", HOST_PAGE_MODAL);
static const HostPageDef g_hud = DEF("hud", HOST_PAGE_HUD);
static const HostPageDef g_hud2 = DEF("hud2", HOST_PAGE_HUD);
static const HostPageDef g_bare = { "bare", HOST_PAGE_MODAL, 0, 0, 0, 0, 0, 0 };

static struct Page a, b, hud, hud2;
static char g_capture[64];
static HostPages g_p;

static void capture(void *u, int on)
{
    (void)u;
    strcat(g_capture, on ? "+" : "-");
    if (on) note(&a, "captured");
}

static void setup(void)
{
    HostPagesHost host = { NULL, capture };
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    memset(&hud, 0, sizeof hud);
    memset(&hud2, 0, sizeof hud2);
    a.take = b.take = HOST_UI_EVENT_HANDLED;
    a.color = 0xFFFF0000u;
    b.color = 0xFF00FF00u;
    hud.color = 0xFF0000FFu;
    g_capture[0] = '\0';
    host_pages_init(&g_p, &host);
    CHECK(host_pages_register(&g_p, &g_a, &a) == 0);
    CHECK(host_pages_register(&g_p, &g_b, &b) == 0);
    CHECK(host_pages_register(&g_p, &g_hud, &hud) == 0);
    CHECK(host_pages_register(&g_p, &g_hud2, &hud2) == 0);
    CHECK(host_pages_register(&g_p, &g_bare, NULL) == 0);
}

static void test_registry(void)
{
    static const HostPageDef noname = { NULL, HOST_PAGE_HUD, 0, 0, 0, 0, 0, 0 };
    setup();
    CHECK(host_pages_register(&g_p, &g_a, &a) == -1);
    CHECK(host_pages_register(&g_p, &noname, NULL) == -1);
    CHECK(host_pages_open(&g_p, "nope") == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_close(&g_p, "nope") == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_close(&g_p, "a") == HOST_UI_EVENT_HANDLED);
    CHECK(!host_pages_visible(&g_p) && a.log[0] == '\0');

    static HostPageDef many[HOST_PAGES_MAX];
    static char ids[HOST_PAGES_MAX][8];
    host_pages_init(&g_p, NULL);
    for (int i = 0; i < HOST_PAGES_MAX; i++) {
        snprintf(ids[i], sizeof ids[i], "p%d", i);
        many[i].id = ids[i];
        CHECK(host_pages_register(&g_p, &many[i], NULL) == 0);
    }
    CHECK(host_pages_register(&g_p, &g_a, &a) == -1);
}

static void test_modal_stack(void)
{
    setup();
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_UP, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_open(&g_p, "a") & HOST_UI_EVENT_OPENED);
    CHECK(strcmp(a.log, "captured open ") == 0);        /* input freed first */
    CHECK(host_pages_open(&g_p, "a") == HOST_UI_EVENT_HANDLED);
    host_pages_open(&g_p, "b");
    CHECK(strcmp(g_capture, "+") == 0);
    a.log[0] = '\0';
    host_pages_key(&g_p, HOST_UI_KEY_UP, 0);
    host_pages_char(&g_p, 'x');
    host_pages_mouse(&g_p, HW_MOUSE_DOWN, 1, 1, 0, 0);
    host_pages_mouse(&g_p, HW_MOUSE_UP, 1, 1, 0, 0);
    host_pages_mouse(&g_p, HW_MOUSE_WHEEL, 1, 1, 0, 2);
    CHECK(a.log[0] == '\0');                            /* only the top page */
    CHECK(strcmp(b.log, "open key char down up wheel ") == 0);
    CHECK(b.last.wheel == 2);

    /* Whatever a page returns, a modal event never reaches the guest. */
    b.take = HOST_UI_EVENT_IGNORED;
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_UP, 0) & HOST_UI_EVENT_HANDLED);
    CHECK(host_pages_char(&g_p, 'x') & HOST_UI_EVENT_HANDLED);
    CHECK(host_pages_mouse(&g_p, HW_MOUSE_UP, 1, 1, 1, 0) & HOST_UI_EVENT_HANDLED);
    /* An ignored Escape closes the page. */
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_ESCAPE, 0) & HOST_UI_EVENT_CLOSED);
    CHECK(!host_pages_is_open(&g_p, "b") && host_pages_is_open(&g_p, "a"));
    CHECK(strcmp(g_capture, "+") == 0);
    CHECK(!(host_pages_key(&g_p, HOST_UI_KEY_ESCAPE, 0) & HOST_UI_EVENT_CLOSED));
    /* Closing from the middle keeps the rest. */
    host_pages_open(&g_p, "b");
    host_pages_close(&g_p, "a");
    CHECK(host_pages_is_open(&g_p, "b") && host_pages_modal_open(&g_p));
    CHECK(host_pages_is_top(&g_p, "b") && !host_pages_is_top(&g_p, "none"));
    host_pages_close(&g_p, "b");
    CHECK(strcmp(g_capture, "+-") == 0 && !host_pages_modal_open(&g_p));

    host_pages_open(&g_p, "bare");
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_F9, 0) & HOST_UI_EVENT_CLOSED);
}

static void test_hud(void)
{
    setup();
    host_pages_open(&g_p, "hud");
    CHECK(g_capture[0] == '\0' && !host_pages_modal_open(&g_p));
    CHECK(host_pages_visible(&g_p));
    /* Ignored events fall through to the guest. */
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_UP, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_char(&g_p, 'x') == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_mouse(&g_p, HW_MOUSE_DOWN, 1, 1, 0, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_mouse(&g_p, HW_MOUSE_UP, 1, 1, 0, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(strcmp(hud.log, "open key char down ") == 0); /* no orphan release */
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_ESCAPE, 0) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_is_open(&g_p, "hud"));

    /* A taken press also takes its release, wherever that lands. */
    hud.take = HOST_UI_EVENT_HANDLED;
    CHECK(host_pages_mouse(&g_p, HW_MOUSE_DOWN, 1, 1, 0, 0) != 0);
    hud.take = HOST_UI_EVENT_IGNORED;
    CHECK(host_pages_mouse(&g_p, HW_MOUSE_UP, 600, 300, 0, 0) != 0);
    CHECK(host_pages_mouse(&g_p, HW_MOUSE_UP, 600, 300, 0, 0) == 0);
    /* Topmost HUD page first. */
    host_pages_open(&g_p, "hud2");
    hud2.take = HOST_UI_EVENT_HANDLED;
    hud.log[0] = '\0';
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_UP, 0) != 0 && hud.log[0] == '\0');
    /* A modal page takes over all input. */
    host_pages_open(&g_p, "a");
    hud2.log[0] = '\0';
    host_pages_key(&g_p, HOST_UI_KEY_UP, 0);
    host_pages_mouse(&g_p, HW_MOUSE_DOWN, 1, 1, 0, 0);
    CHECK(hud2.log[0] == '\0');
}

/* Shortcuts carry their modifiers, stop at a modal page, and otherwise go on
 * to the guest. */
/* A release that the backend never got: each held button goes up once, where
 * the pointer was, on the page that has it. */
static void test_lost_release(void)
{
    setup();
    host_pages_open(&g_p, "a");
    a.log[0] = 0;
    host_pages_release_buttons(&g_p);
    CHECK(!a.log[0]);
    host_pages_mouse(&g_p, HW_MOUSE_DOWN, 10, 10, 0, 0);
    host_pages_mouse(&g_p, HW_MOUSE_DOWN, 10, 10, 1, 0);
    host_pages_mouse(&g_p, HW_MOUSE_UP, 10, 10, 1, 0);
    host_pages_mouse(&g_p, HW_MOUSE_MOVE, 40, 30, 0, 0);
    a.log[0] = 0;
    host_pages_release_buttons(&g_p);
    host_pages_release_buttons(&g_p);
    CHECK(!strcmp(a.log, "up ") && a.last.button == 0 && a.last.x == 40 && a.last.y == 30);
    host_pages_close(&g_p, "a");
    host_pages_open(&g_p, "hud");
    hud.take = HOST_UI_EVENT_HANDLED;
    host_pages_mouse(&g_p, HW_MOUSE_DOWN, 5, 5, 0, 0);
    hud.log[0] = 0;
    host_pages_release_buttons(&g_p);
    CHECK(!strcmp(hud.log, "up ") && !g_p.hud_grab[0]);
}

static void test_modifiers(void)
{
    const unsigned ctrl = HOST_UI_MOD_CTRL;
    setup();
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_V, ctrl) == HOST_UI_EVENT_IGNORED);
    host_pages_open(&g_p, "hud");
    g_mods = 99;
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_V, ctrl) == HOST_UI_EVENT_IGNORED);
    CHECK(g_mods == ctrl);
    host_pages_open(&g_p, "a");
    a.take = HOST_UI_EVENT_IGNORED;
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_C, ctrl | HOST_UI_MOD_SHIFT) &
          HOST_UI_EVENT_HANDLED);
    CHECK(g_mods == (ctrl | HOST_UI_MOD_SHIFT));
    host_pages_close(&g_p, "a");
    CHECK(host_pages_key(&g_p, HOST_UI_KEY_C, ctrl) == HOST_UI_EVENT_IGNORED);
    CHECK(host_pages_key_repeats(HOST_UI_KEY_DOWN) &&
          host_pages_key_repeats(HOST_UI_KEY_BACKSPACE));
    CHECK(!host_pages_key_repeats(HOST_UI_KEY_ENTER) &&
          !host_pages_key_repeats(HOST_UI_KEY_SPACE));
    CHECK(!host_pages_key_repeats(HOST_UI_KEY_ESCAPE) &&
          !host_pages_key_repeats(HOST_UI_KEY_F9));
    CHECK(hw_mods_ctrl(ctrl) && hw_mods_ctrl(ctrl | HOST_UI_MOD_SHIFT));
    CHECK(!hw_mods_ctrl(ctrl | HOST_UI_MOD_ALT) && !hw_mods_ctrl(0));
}

static void test_render(void)
{
    HwSurface s = { 0 };
    setup();
    CHECK(host_pages_render(&g_p, &s) == 0 && s.px == NULL);
    host_pages_set_client(&g_p, 1280, 700);
    host_pages_open(&g_p, "hud");
    CHECK(host_pages_update(&g_p, &s) == 1);
    CHECK(s.w == 1280 && s.h == 700);
    CHECK(s.px[0] == hud.color && s.px[19] == hud.color && s.px[20] == 0);
    /* HUD, then the wash, then the modal page, regardless of open order. */
    host_pages_open(&g_p, "a");
    host_pages_open(&g_p, "hud2");
    hud2.color = 0;
    host_pages_update(&g_p, &s);
    CHECK(s.px[0] == a.color);
    CHECK(s.px[s.w * s.h - 1] == g_p.theme->color[HW_COL_DIM]);

    unsigned long f = g_p.frame;
    CHECK(host_pages_update(&g_p, &s) == 1 && g_p.frame == f);  /* cached */
    host_pages_mouse(&g_p, HW_MOUSE_MOVE, 50, 51, 0, 0);
    CHECK(a.last.x == 25 && a.last.y == 25);            /* client -> logical */
    host_pages_update(&g_p, &s);
    CHECK(g_p.frame == f + 1);
    host_pages_mouse(&g_p, HW_MOUSE_MOVE, 50, 51, 0, 0);
    host_pages_update(&g_p, &s);
    CHECK(g_p.frame == f + 1);                          /* pointer idle */
    host_pages_mouse(&g_p, HW_MOUSE_MOVE, -1, -1, 0, 0);
    CHECK(a.last.x == -1 && a.last.y == -1);
    host_pages_set_client(&g_p, 640, 350);
    host_pages_update(&g_p, &s);
    CHECK(s.w == 640 && g_p.frame == f + 2);
    host_pages_set_scale(&g_p, 1);
    host_pages_set_client(&g_p, 1280, 700);
    CHECK(host_pages_view(&g_p).scale == 1 && host_pages_view(&g_p).w == 1280);
    /* A page may ask for another frame from inside render. */
    a.reopen = &g_p;
    host_pages_update(&g_p, &s);
    f = g_p.frame;
    host_pages_update(&g_p, &s);
    CHECK(g_p.frame == f + 1);
    hw_surface_free(&s);
}

int main(void)
{
    test_registry();
    test_modal_stack();
    test_hud();
    test_lost_release();
    test_modifiers();
    test_render();
    return ht_finish("host_pages");
}
