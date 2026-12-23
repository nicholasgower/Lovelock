/*
 * page_reference_test.c - the reference page: topics, search, scrolling,
 * levels of Esc, mouse, and drawing at several window sizes.
 *
 * host-test-sources: src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/page_reference.c
 * host-test-sources: src/recomp/host/reference_entries.c
 * host-test-sources: src/recomp/host/host_actions.c
 * host-test-sources: src/recomp/host/host_gamepad.c
 * host-test-sources: src/recomp/host/host_pointer.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/host_actions.h"
#include "recomp/host/page_reference.h"
#include "recomp/host/reference_entries.h"

static HostPages g_registry, *g_pages = &g_registry;
static char g_err[256];

static void press(void *u) { (void)u; }

static const HostActionDef g_defs[] = {
    { "overlay", "Settings", "F9", press, NULL, NULL, 0 },
    { "screenshot", "Screenshot", "F12", press, NULL, NULL, 0 },
    { "reference", "Reference", "Ctrl+F2", press, NULL, NULL, 0 },
    { "screenshot_copy", "Copy", "F6", press, NULL, NULL, 0 },
};
enum { DEFS = sizeof g_defs / sizeof g_defs[0], SHOT = 1 };

static void setup(int w, int h)
{
    host_pages_init(g_pages, NULL);
    host_actions_init(NULL);
    for (int i = 0; i < DEFS; i++)
        CHECK(host_action_register(&g_defs[i], g_err, sizeof g_err) == i);
    CHECK(host_reference_page_register(g_pages) == 0);
    host_pages_set_client(g_pages, w, h);
    CHECK(host_pages_open(g_pages, HOST_PAGE_REFERENCE) & HOST_UI_EVENT_OPENED);
}

static HostReferenceView view(void)
{
    HostReferenceView v;
    host_reference_page_view(&v);
    return v;
}
static int is_open(void) { return host_pages_is_open(g_pages, HOST_PAGE_REFERENCE); }
static void key(HostUiKey k) { host_pages_key(g_pages, k, 0); }
static void type(const char *s)
{
    for (; *s; s++) {
        if (*s == ' ') key(HOST_UI_KEY_SPACE);      /* both arrive */
        host_pages_char(g_pages, (uint32_t)(unsigned char)*s);
    }
}
static void click(HwRect r)
{
    int x = r.x + r.w / 3, y = r.y + r.h / 2;
    CHECK(r.w > 0 && r.h > 0);
    host_pages_mouse(g_pages, HW_MOUSE_DOWN, x, y, 0, 0);
    host_pages_mouse(g_pages, HW_MOUSE_UP, x, y, 0, 0);
}
static void wheel(HwRect r, int notches)
{
    host_pages_mouse(g_pages, HW_MOUSE_WHEEL, r.x + r.w / 3, r.y + r.h / 2, 0,
                     notches);
}

/* ---- the topics ---------------------------------------------------------- */

static void test_content(void)
{
    char body[HOST_REFERENCE_BODY_MAX];
    int last = 0, seen[HOST_REF_CATEGORIES] = { 0 };
    setup(640, 350);
    for (int i = 0; i < host_reference_count(); i++) {
        const HostReferenceEntry *e = host_reference_entry(i);
        CHECKF(host_reference_find(e->id) == i, "duplicate id %s", e->id);
        CHECKF(e->id[strspn(e->id, "abcdefghijklmnopqrstuvwxyz0123456789_")] ==
               '\0' && strlen(e->id) < 40, "id %s", e->id);
        CHECKF((int)e->category >= last, "%s is outside its category", e->id);
        last = (int)e->category;
        seen[last] = 1;
        CHECKF(e->title[0] && strlen(e->title) <= 25, "title of %s", e->id);
        CHECKF(e->source && e->source[0], "%s has no source", e->id);
        CHECKF(e->words != NULL, "%s has no words field", e->id);
        host_reference_body(i, body, sizeof body);
        CHECKF(strlen(body) >= 40 && strlen(body) < sizeof body - 80,
               "length of %s", e->id);
        CHECKF(!strpbrk(body, "{}"), "%s has an open placeholder", e->id);
        for (const char *s = body, *end; *s; s = end) {
            end = s;
            uint32_t cp = hw_utf8_next(&end);
            CHECKF(cp == '\n' || hw_glyph_index(cp) >= 0, "character in %s",
                   e->id);
        }
        /* Every placeholder names an action some topic describes. */
        for (const char *s = strchr(e->body, '{'); s; s = strchr(s + 1, '{')) {
            char id[40] = "";
            int known;
            sscanf(s, "{%39[a-z0-9_]}", id);
            known = host_reference_describes(id);
            CHECKF(known, "%s mentions unknown action '%s'", e->id, id);
        }
    }
    for (int c = 0; c < HOST_REF_CATEGORIES; c++) {
        CHECKF(seen[c] || c == HOST_REF_PACKS, "category %d is empty", c);
        CHECK(host_reference_category((HostReferenceCategory)c)[0]);
    }
    CHECK(host_reference_missing_action() == NULL);

    /* host_ui_test.py passes the ids of all HostActionDef tables in src/. */
    const char *ids = getenv("LOVELOCK_ACTION_IDS");
    CHECKF(ids && *ids, "run this test with tools/host_ui_test.py");
    char id[40];
    for (int n = 0; ids && sscanf(ids, "%39s%n", id, &n) == 1; ids += n)
        CHECKF(host_reference_describes(id),
               "shortcut '%s' needs a topic in reference_entries.c", id);
    static const HostActionDef extra = { "extra", "Extra", "", press, NULL, NULL, 0 };
    CHECK(host_action_register(&extra, g_err, sizeof g_err) == DEFS);
    CHECK(host_reference_missing_action() &&
          !strcmp(host_reference_missing_action(), "extra"));
}

static void test_live_shortcuts(void)
{
    char body[HOST_REFERENCE_BODY_MAX];
    HostBinding b, none = { HOST_BIND_NONE, 0, 0 };
    int shot = host_reference_find("screenshot");
    setup(640, 350);
    CHECK(strstr(host_reference_body(shot, body, sizeof body), "F12"));
    CHECK(host_binding_parse("Ctrl+F7", &b) == 0);
    CHECK(host_action_assign(SHOT, 0, b, g_err, sizeof g_err) == 0);
    CHECK(strstr(host_reference_body(shot, body, sizeof body), "Ctrl+F7"));
    CHECK(!strstr(body, "F12"));
    /* A topic with several actions names each. */
    CHECK(strstr(body, "Screenshot: Ctrl+F7\nCopy: F6\n\n"));
    type("ctrl+f7");
    CHECK(view().found > 0);
    CHECK(host_action_assign(SHOT, 0, none, g_err, sizeof g_err) == 0);
    CHECK(strstr(host_reference_body(shot, body, sizeof body), "no shortcut"));

    char tiny[8];
    CHECK(strlen(host_reference_body(shot, tiny, sizeof tiny)) < sizeof tiny);
}

/* ---- the page ------------------------------------------------------------ */

static void test_search(void)
{
    setup(640, 350);
    CHECK(view().found == host_reference_count());
    type("RAINfall");
    CHECK(view().topic == host_reference_find("rainfall"));   /* title first */
    int one = view().found;
    CHECK(one > 1 && one < host_reference_count());
    type(" wind");                      /* every word must match */
    CHECK(view().found > 0 && view().found < one);
    type(" zzz");
    CHECK(view().found == 0 && view().topic == -1);
    /* Nothing to choose or read, and nothing breaks. */
    key(HOST_UI_KEY_DOWN);
    key(HOST_UI_KEY_PAGE_UP);
    key(HOST_UI_KEY_ENTER);
    CHECK(!view().reading && is_open());
    for (int i = 0; i < 4; i++) key(HOST_UI_KEY_BACKSPACE);
    CHECK(view().found > 0);
    host_pages_key(g_pages, HOST_UI_KEY_A, HOST_UI_MOD_CTRL);
    key(HOST_UI_KEY_DELETE);
    CHECK(view().found == host_reference_count());

    /* A new visit starts without the old search but at the same topic. */
    type("daisy");
    int t = view().topic;
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open());
    host_pages_open(g_pages, HOST_PAGE_REFERENCE);
    CHECK(view().found == host_reference_count() && view().topic == t);
    HwRect r;
    CHECK(host_reference_page_row(t, &r));
}

static void test_list_keys(void)
{
    setup(640, 350);
    CHECK(view().topic == 0);
    for (int i = 1; i < host_reference_count(); i++) {
        HwRect r;
        key(HOST_UI_KEY_DOWN);
        CHECK(view().topic == i && host_reference_page_row(i, &r));
    }
    key(HOST_UI_KEY_DOWN);
    CHECK(view().topic == 0);           /* wraps, headings skipped */
    key(HOST_UI_KEY_UP);
    CHECK(view().topic == host_reference_count() - 1);
    for (int i = 0; i < host_reference_count(); i++) key(HOST_UI_KEY_PAGE_UP);
    CHECK(view().topic == 0);
    key(HOST_UI_KEY_PAGE_DOWN);
    CHECK(view().topic > 1);
}

static int longest(void)
{
    char body[HOST_REFERENCE_BODY_MAX];
    int best = 0;
    size_t most = 0;
    for (int i = 0; i < host_reference_count(); i++) {
        size_t n = strlen(host_reference_body(i, body, sizeof body));
        if (n > most) { most = n; best = i; }
    }
    return best;
}

/* Reading, in a view that shows only the list or the text. */
static void test_small(void)
{
    HwRect r;
    setup(320, 200);
    int t = longest();
    for (int i = 0; i < t; i++) key(HOST_UI_KEY_DOWN);
    CHECK(view().topic == t && view().list.w && !view().text.w);
    key(HOST_UI_KEY_ENTER);
    CHECK(view().reading && !view().list.w && view().text.w);
    CHECK(view().max_offset > 0);
    key(HOST_UI_KEY_DOWN);
    int step = view().offset;
    CHECK(step > 0);
    key(HOST_UI_KEY_UP);
    CHECK(view().offset == 0);
    type(" ");                          /* a page, and not into the search */
    CHECK(view().offset > step || view().offset == view().max_offset);
    CHECK(view().reading && view().found == host_reference_count());
    key(HOST_UI_KEY_END);
    CHECK(view().offset == view().max_offset);
    key(HOST_UI_KEY_HOME);
    wheel(view().text, -1);
    CHECK(view().offset > 0);
    wheel(view().text, 50);
    CHECK(view().offset == 0);
    r = view().text;                    /* the bottom of the scroll bar */
    host_pages_mouse(g_pages, HW_MOUSE_DOWN, r.x + r.w - 4, r.y + r.h - 8, 0, 0);
    host_pages_mouse(g_pages, HW_MOUSE_UP, r.x + r.w - 4, r.y + r.h - 8, 0, 0);
    CHECK(view().offset > 0);

    /* One level per Esc. */
    key(HOST_UI_KEY_ESCAPE);
    CHECK(is_open() && !view().reading && view().topic == t);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!is_open() && !host_pages_visible(g_pages));

    /* Mouse only: open a topic, go back, scroll the list, close. */
    host_pages_open(g_pages, HOST_PAGE_REFERENCE);
    wheel(view().list, 50);
    CHECK(host_reference_page_row(1, &r));
    click(r);
    CHECK(view().reading && view().topic == 1 && view().offset == 0);
    click(view().button);
    CHECK(is_open() && !view().reading);
    wheel(view().list, -50);
    CHECK(host_reference_page_row(host_reference_count() - 1, &r));
    CHECK(view().topic == 1);
    click(view().button);
    CHECK(!is_open());

    /* A scroll bar held while the page closes is let go. */
    host_pages_open(g_pages, HOST_PAGE_REFERENCE);
    wheel(view().list, 50);
    r = view().list;
    host_pages_mouse(g_pages, HW_MOUSE_DOWN, r.x + r.w - 4, r.y + 4, 0, 0);
    host_pages_close(g_pages, HOST_PAGE_REFERENCE);
    host_pages_open(g_pages, HOST_PAGE_REFERENCE);
    CHECK(host_reference_page_row(view().topic, &r));
    HwRect first = r;
    host_pages_mouse(g_pages, HW_MOUSE_MOVE, view().list.x + 20,
                     view().list.y + view().list.h, 0, 0);
    CHECK(host_reference_page_row(view().topic, &r) && r.y == first.y);
    host_pages_close(g_pages, HOST_PAGE_REFERENCE);

    /* Typing while reading searches again. */
    host_pages_open(g_pages, HOST_PAGE_REFERENCE);
    key(HOST_UI_KEY_ENTER);
    type("biome");
    CHECK(!view().reading && view().topic == host_reference_find("biomes"));
}

static void test_large(void)
{
    HwRect r;
    setup(640, 350);
    CHECK(view().list.w && view().text.w && !view().reading);
    CHECK(host_reference_page_row(2, &r));
    click(r);
    CHECK(view().topic == 2 && !view().reading);
    click(view().text);
    CHECK(view().reading);
    click(view().search);
    CHECK(!view().reading);
    key(HOST_UI_KEY_TAB);
    CHECK(view().reading);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!view().reading && is_open());
    key(HOST_UI_KEY_ENTER);
    key(HOST_UI_KEY_F9);                /* closes whatever has the focus */
    CHECK(!is_open());
}

static void test_resize(void)
{
    static const int sizes[][2] = { { 320, 200 }, { 1920, 1080 }, { 640, 350 } };
    HwRect r;
    setup(1280, 1000);
    for (int i = 0; i < host_reference_count() / 2; i++) key(HOST_UI_KEY_DOWN);
    int t = view().topic;
    for (int i = 0; i < 3; i++) {
        host_pages_set_client(g_pages, sizes[i][0], sizes[i][1]);
        CHECK(view().topic == t && host_reference_page_row(t, &r));
        CHECK(r.y >= view().list.y &&
              r.y + r.h <= view().list.y + view().list.h);
    }
}

/* Every topic fits its box at every size: the title is whole and scrolling to
 * the end reaches the last line. */
static void test_render(void)
{
    static const int sizes[][2] = {
        { 320, 200 }, { 379, 239 }, { 480, 300 }, { 560, 240 }, { 640, 350 },
        { 960, 540 }, { 1920, 1080 }, { 3840, 2160 }
    };
    HwSurface s = { 0 };
    for (int i = 0; i < (int)(sizeof sizes / sizeof sizes[0]); i++) {
        int w = sizes[i][0], h = sizes[i][1];
        setup(w, h);
        for (int t = 0; t < host_reference_count(); t++) {
            HwRect r;
            CHECKF(view().topic == t && host_reference_page_row(t, &r),
                   "%dx%d: topic %d is not listed", w, h, t);
            key(HOST_UI_KEY_ENTER);
            key(HOST_UI_KEY_END);
            HostReferenceView v = view();
            CHECKF(v.offset == v.max_offset && v.text.h > 0 &&
                   v.text.x >= 0 && v.text.y >= 0 &&
                   v.text.x + v.text.w <= w && v.text.y + v.text.h <= h,
                   "%dx%d: text of topic %d", w, h, t);
            if (t % 8 == 0) CHECK(host_pages_render(g_pages, &s) == 1);
            if (!i) layout_check(g_pages, "reference");
            key(HOST_UI_KEY_ESCAPE);
            if (t % 8 == 0) CHECK(host_pages_render(g_pages, &s) == 1);
            if (!i) layout_check(g_pages, "reference");
            key(HOST_UI_KEY_DOWN);
        }
    }
    hw_surface_free(&s);
}

static void test_speech(void)
{
    setup(640, 350);
    SPEAKS(g_pages, HOST_PAGE_REFERENCE, "Reference|edit, empty|Type to search||Up/Down");
}

int main(void)
{
    test_content();
    test_live_shortcuts();
    test_search();
    test_list_keys();
    test_small();
    test_large();
    test_resize();
    test_render();
    test_speech();
    return ht_finish("page_reference_test");
}
