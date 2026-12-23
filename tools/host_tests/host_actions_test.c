/*
 * host_actions_test.c - host shortcuts: dispatch, conflicts, capture and the
 * shortcuts file.
 *
 * host-test-sources: src/recomp/host/host_actions.c
 * host-test-sources: src/recomp/host/host_gamepad.c
 * host-test-sources: src/recomp/host/host_pointer.c
 * host-test-sources: src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_widgets.c
 */
#include "host_test.h"
#include "recomp/host/host_actions.h"
#include "recomp/host/host_gamepad.h"
#include "recomp/host/host_widgets.h"
#include "recomp/keymap.h"
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#define remove_dir(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define make_dir(p) mkdir(p, 0777)
#define remove_dir(p) rmdir(p)
#endif

#define SHIFT HOST_UI_MOD_SHIFT
#define CTRL HOST_UI_MOD_CTRL
#define ALT HOST_UI_MOD_ALT
#define FILE_NAME "shortcuts.ini"

static char g_log[256];         /* "+id" per press, "-id" per release */
static char g_err[256];
static int g_open_on_press;     /* press acts like opening an overlay */

static void note(const char *sign, const char *id)
{
    size_t n = strlen(g_log);
    snprintf(g_log + n, sizeof g_log - n, "%s%s ", sign, id);
}
static void on_press(void *u)
{
    note("+", (const char *)u);
    if (g_open_on_press) host_actions_release_all();
}
static void on_release(void *u) { note("-", (const char *)u); }

#define DEF(name, keys) \
    { name, name " label", keys, on_press, on_release, (void *)name, 1 }
static const HostActionDef g_defs[] = {
    DEF("overlay", "F9"),
    DEF("fullscreen", "F11, Alt+Enter"),
    DEF("screenshot", "F12"),
    DEF("screenshot_copy", "Ctrl+F12"),
    DEF("screenshot_reveal", "Shift+F12"),
    DEF("turbo", ""),
};
enum { OVERLAY, FULL, SHOT, COPY, REVEAL, TURBO, COUNT };

/* hotkey_lookup_table as it is in SIMEARTH.EXE. */
static const uint8_t g_hotkeys[HOST_GUEST_HOTKEYS] = {
    0x48, 0x50, 0x4B, 0x4D, 0x47, 0x4F, 0x49, 0x51, 0x4C, 0x52, 0x53, 0x39,
    0x3B, 0x19, 0x4E, 0x4A, 0x1E, 0x2C
};
/* menu_key_table as it is in SIMEARTH.EXE. */
#define MENU_KEY(k, t) (k) & 0xFF, (k) >> 8, (t) & 0xFF, (t) >> 8
static const uint8_t g_menu_keys[] = {
    MENU_KEY(0x821, 0xFE00), MENU_KEY(0x811, 0xFE01), MENU_KEY(0x832, 0xFE02),
    MENU_KEY(0x822, 0xFE03), MENU_KEY(0x818, 0xFE04), MENU_KEY(0x81F, 0xFE05),
    MENU_KEY(0x820, 0xFE06), MENU_KEY(0x83C, 0xFE00), MENU_KEY(0x83D, 0xFE01),
    MENU_KEY(0x83E, 0xFE02), MENU_KEY(0x83F, 0xFE03), MENU_KEY(0x840, 0xFE04),
    MENU_KEY(0x841, 0xFE05), MENU_KEY(0x842, 0xFE06), MENU_KEY(0x30, 0xFD53),
    MENU_KEY(0x31, 0xFD52), MENU_KEY(0x32, 0xFD51), MENU_KEY(0x33, 0xFD50),
    MENU_KEY(0x0E, 0xFD00), MENU_KEY(0x13, 0xFD02), MENU_KEY(0x0C, 0xFD01),
    MENU_KEY(0x05, 0xFD10), MENU_KEY(0x0D, 0xFD11), MENU_KEY(0x0F, 0xFD12),
    MENU_KEY(0x07, 0xFD13), MENU_KEY(0x08, 0xFD14), MENU_KEY(0x12, 0xFD15),
    MENU_KEY(0x14, 0xFD16), MENU_KEY(0x15, 0xFD41), MENU_KEY(0x04, 0xFD61),
    MENU_KEY(0x18, 0xFD07), 0, 0, 0, 0
};
static struct KeyMap g_map;
static int g_game_defaults;

static void count_game_defaults(const char *line)
{
    if (strstr(line, "is a key of the game")) g_game_defaults++;
}

static uint32_t azerty(uint16_t code)
{
    return code == 0x10 ? 'a' : code == 0x1E ? 'q' : code == 0x03 ? 0xE9 : 0;
}

static uint32_t swapped_s(uint16_t code)
{
    return code == 0x30 ? 's' : code == 0x1F ? 'b' : 0;
}

static HostActionsEnv g_test_env;

static void setup(void)
{
    HostActionsEnv env;
    memset(&env, 0, sizeof env);
    env.guest_hotkeys = g_hotkeys;
    env.guest_hotkey_n = sizeof g_hotkeys;
    env.guest_menu_keys = g_menu_keys;
    env.guest_menu_key_n = HOST_GUEST_MENU_KEYS;
    env.log = count_game_defaults;
    env.keymap = &g_map;
    keymap_init(&g_map);
    g_test_env = env;
    host_actions_init(&env);
    for (int i = 0; i < COUNT; i++)
        CHECK(host_action_register(&g_defs[i], g_err, sizeof g_err) == i);
    g_log[0] = '\0';
    g_open_on_press = 0;
}

static HostBinding key(const char *text)
{
    HostBinding b;
    CHECKF(host_binding_parse(text, &b) == 0, "parse %s", text);
    return b;
}

static int down(const char *k) { return host_actions_key(key(k), 1, 0); }
static int repeat(const char *k) { return host_actions_key(key(k), 1, 1); }
static int up(const char *k) { return host_actions_key(key(k), 0, 0); }
static void modifier(uint16_t code, unsigned mods, int is_down)
{
    host_actions_key(host_bind_key(code, mods), is_down, 0);
}

static int log_is(const char *want)
{
    int same = !strcmp(g_log, want);
    if (!same) printf("log '%s', expected '%s'\n", g_log, want);
    g_log[0] = '\0';
    return same;
}

static int bound(int action, const char *want)
{
    char buf[80];
    host_action_text(action, buf, sizeof buf);
    if (!strcmp(buf, want)) return 1;
    printf("action %d has '%s', expected '%s'\n", action, buf, want);
    return 0;
}

static void write_file(const char *text)
{
    FILE *f = fopen(FILE_NAME, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static int file_has(const char *name, const char *want)
{
    static char buf[8192];
    FILE *f = fopen(name, "rb");
    if (!f) return 0;
    buf[fread(buf, 1, sizeof buf - 1, f)] = '\0';
    fclose(f);
    return strstr(buf, want) != NULL;
}

static void test_text(void)
{
    static const char *const good[] = {
        "none", "F1", "F24", "Ctrl+Alt+Shift+F12", "Alt+Enter", "Ctrl+P",
        "Shift+Comma", "PageUp", "Num5", "NumPlus", "Pause", "0", "Pad:Start",
        "Pad:LT"
    };
    static const char *const bad[] = {
        "", "F0", "F25", "Ctrl+", "Ctrl", "Foo+A", "Ctrl+Ctrl+A", "AA", "+",
        "Pad:", "Pad:Q", "Pad:none", "Wheel:Up", "Ctrl+Pad:A"
    };
    char buf[48];
    HostBinding b;
    setup();
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        b = key(good[i]);
        CHECKF(!strcmp(host_binding_text(b, buf, sizeof buf), good[i]),
               "%s became %s", good[i], buf);
    }
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECKF(host_binding_parse(bad[i], &b) != 0, "accepted '%s'", bad[i]);
    CHECK(host_binding_equal(key(" ctrl + shift + f5 "), key("Shift+Ctrl+F5")));

    /* SDL scancodes and Win32 scan codes name the same keys. */
    CHECK(host_key_from_hid(66) == HOST_KEY_F9);
    CHECK(host_key_from_hid(40) == HOST_KEY_ENTER);
    CHECK(host_key_from_hid(88) == HOST_KEY_ENTER);
    CHECK(host_key_from_hid(82) == (HOST_KEY_EXT | 0x48));
    CHECK(host_key_from_hid(96) == 0x48);
    CHECK(host_key_from_hid(104) == host_key_f(13));
    CHECK(host_key_from_hid(0) == 0);

    HostActionsEnv env;
    memset(&env, 0, sizeof env);
    env.key_char = azerty;
    host_actions_init(&env);
    CHECK(!strcmp(host_binding_label(key("Ctrl+Q"), buf, sizeof buf), "Ctrl+A"));
    CHECK(!strcmp(host_binding_label(key("2"), buf, sizeof buf), "\xC3\xA9"));
    CHECK(!strcmp(host_binding_label(key("W"), buf, sizeof buf), "W"));
    CHECK(!strcmp(host_binding_text(key("Ctrl+Q"), buf, sizeof buf), "Ctrl+Q"));
}

static void test_register(void)
{
    static const HostActionDef dup = DEF("turbo", "F2");
    static const HostActionDef upper = DEF("Turbo2", "F2");
    static const HostActionDef junk = DEF("junk", "F99");
    static const HostActionDef three = DEF("three", "F2, F3, F4");
    static const HostActionDef pad = DEF("pad", "F2, Wheel:Up");
    static const HostActionDef clash = DEF("clash", "F2, F11");
    static const HostActionDef taken = DEF("taken", "Ctrl+Shift+F9");
    setup();
    CHECK(host_action_register(&dup, g_err, sizeof g_err) < 0);
    CHECK(host_action_register(&upper, g_err, sizeof g_err) < 0);
    CHECK(host_action_register(&junk, g_err, sizeof g_err) < 0);
    CHECK(host_action_register(&three, g_err, sizeof g_err) < 0);
    CHECK(host_action_register(&pad, g_err, sizeof g_err) < 0);
    CHECK(host_action_register(&clash, g_err, sizeof g_err) < 0);
    CHECK(strstr(g_err, "F11 belongs to 'fullscreen'") != NULL);
    CHECK(host_action_register(&taken, NULL, 0) < 0);
    CHECK(host_action_count() == COUNT && host_action_find("turbo") == TURBO);
    CHECK(host_action(COUNT) == NULL && host_action(-1) == NULL);
    CHECK(bound(FULL, "F11, Alt+Enter") && bound(TURBO, "none"));
}

static void test_dispatch(void)
{
    setup();
    /* What the fixed shortcuts did before the registry. */
    CHECK(host_actions_match(key("F9")) == OVERLAY);
    CHECK(host_actions_match(key("Ctrl+Alt+F9")) == OVERLAY);
    CHECK(host_actions_match(key("Ctrl+Shift+F9")) == OVERLAY);
    CHECK(host_actions_match(key("Shift+F11")) == FULL);
    CHECK(host_actions_match(key("Alt+Enter")) == FULL);
    CHECK(host_actions_match(key("Ctrl+Alt+Enter")) == FULL);
    CHECK(host_actions_match(key("Enter")) == -1);
    CHECK(host_actions_match(key("Ctrl+Enter")) == -1);
    CHECK(host_actions_match(key("F12")) == SHOT);
    CHECK(host_actions_match(key("Alt+F12")) == SHOT);
    CHECK(host_actions_match(key("Ctrl+F12")) == COPY);
    CHECK(host_actions_match(key("Ctrl+Shift+F12")) == COPY);
    CHECK(host_actions_match(key("Alt+Shift+F12")) == REVEAL);
    CHECK(host_actions_match(key("F10")) == -1);
    /* Keys the game opens menus with, and the held one, match exactly. */
    CHECK(host_action_assign(TURBO, 0, key("F8"), g_err, sizeof g_err) == 0);
    CHECK(host_action_assign(TURBO, 1, key("F10"), g_err, sizeof g_err) == 0);
    CHECK(host_actions_match(key("F8")) == TURBO &&
          host_actions_match(key("Shift+F8")) == -1);
    CHECK(host_actions_match(key("F10")) == TURBO &&
          host_actions_match(key("Shift+F10")) == -1);
    CHECK(host_action_reset(TURBO, g_err, sizeof g_err) == 0);

    CHECK(down("F11") && repeat("F11") && repeat("F11") && up("F11"));
    CHECK(log_is("+fullscreen -fullscreen "));
    CHECK(!up("F11") && !down("T") && !up("T"));

    /* The modifier may go up first. */
    CHECK(down("Alt+Enter"));
    CHECK(up("Enter"));
    CHECK(log_is("+fullscreen -fullscreen "));

    /* A repeat never starts an action, but is still kept from the game. */
    CHECK(repeat("F12") && log_is(""));

    /* Two held keys; focus loss releases both, once. */
    CHECK(host_action_assign(TURBO, 0, key("F5"), g_err, sizeof g_err) == 0);
    CHECK(down("F5") && down("F11"));
    host_actions_release_all();
    CHECK(log_is("+turbo +fullscreen -fullscreen -turbo "));
    CHECK(repeat("F5") && !up("F5") && !up("F11") && log_is(""));

    /* Both shortcuts of one action: first down presses, last up releases. */
    CHECK(host_action_assign(TURBO, 1, key("F6"), g_err, sizeof g_err) == 0);
    CHECK(down("F5") && down("F6") && log_is("+turbo "));
    CHECK(up("F5") && log_is(""));
    CHECK(down("F5") && up("F6") && log_is(""));
    CHECK(up("F5") && log_is("-turbo "));
    /* Focus loss, or an overlay that opens, releases it once. */
    CHECK(down("F5") && down("F6"));
    host_actions_release_all();
    CHECK(log_is("+turbo -turbo ") && !up("F5") && !up("F6"));
    CHECK(down("F5") && down("F6") && log_is("+turbo "));
    g_open_on_press = 1;
    CHECK(down("F9"));
    g_open_on_press = 0;
    CHECK(!up("F5") && !up("F6") && !up("F9"));
    CHECK(strstr(g_log, "-turbo ") && strstr(g_log, "-overlay ") &&
          strlen(g_log) == strlen("+overlay -overlay -turbo "));
    g_log[0] = '\0';
    CHECK(host_action_assign(TURBO, 1, key("none"), g_err, sizeof g_err) == 0);

    /* A press whose release got lost does not block the next one. */
    CHECK(down("F5") && down("F5") && up("F5"));
    CHECK(log_is("+turbo -turbo +turbo -turbo "));

    /* Opening an overlay from the press itself. */
    g_open_on_press = 1;
    CHECK(down("F9") && !up("F9"));
    CHECK(log_is("+overlay -overlay "));
    g_open_on_press = 0;

    /* Changing bindings releases what is held. */
    CHECK(down("F5"));
    CHECK(host_action_assign(TURBO, 0, key("F6"), g_err, sizeof g_err) == 0);
    CHECK(log_is("+turbo -turbo ") && !up("F5"));

    /* Letters match exactly: Ctrl+P stays the game's, AltGr+P types. */
    CHECK(host_action_assign(TURBO, 0, key("P"), g_err, sizeof g_err) == 0);
    CHECK(host_actions_match(key("P")) == TURBO);
    CHECK(host_actions_match(key("Ctrl+P")) == -1);
    CHECK(host_actions_match(key("Shift+P")) == -1);
    CHECK(host_actions_match(key("Ctrl+Alt+P")) == -1);
}

static void test_conflicts(void)
{
    static const struct { const char *keys; HostConflict want; } cases[] = {
        /* menu_key_table: F-keys, Alt+letter, digits, Ctrl+letter. */
        { "F2", HOST_CONFLICT_GUEST_HOTKEY }, { "F5", HOST_CONFLICT_GUEST_HOTKEY },
        { "F7", HOST_CONFLICT_GUEST_HOTKEY }, { "F8", HOST_CONFLICT_GUEST_HOTKEY },
        { "F10", HOST_CONFLICT_NONE }, { "Ctrl+F7", HOST_CONFLICT_NONE },
        { "Shift+F7", HOST_CONFLICT_NONE }, { "Ctrl+F6", HOST_CONFLICT_NONE },
        { "Alt+S", HOST_CONFLICT_GUEST_HOTKEY }, { "Alt+F", HOST_CONFLICT_GUEST_HOTKEY },
        { "0", HOST_CONFLICT_GUEST_HOTKEY }, { "3", HOST_CONFLICT_GUEST_HOTKEY },
        { "4", HOST_CONFLICT_GUEST_KEY }, { "Ctrl+0", HOST_CONFLICT_NONE },
        { "Ctrl+S", HOST_CONFLICT_GUEST_HOTKEY }, { "S", HOST_CONFLICT_GUEST_KEY },
        { "Ctrl+T", HOST_CONFLICT_GUEST_HOTKEY }, { "Ctrl+B", HOST_CONFLICT_NONE },
        { "Alt+T", HOST_CONFLICT_NONE }, { "Pause", HOST_CONFLICT_GUEST_KEY },
        { "T", HOST_CONFLICT_GUEST_KEY }, { "Shift+T", HOST_CONFLICT_GUEST_KEY },
        { "Ctrl+Alt+E", HOST_CONFLICT_GUEST_KEY },
        { "Enter", HOST_CONFLICT_GUEST_HOTKEY }, { "Tab", HOST_CONFLICT_GUEST_KEY },
        /* hotkey_lookup_table, with the modifiers each arm accepts. */
        { "Up", HOST_CONFLICT_GUEST_HOTKEY }, { "Num8", HOST_CONFLICT_GUEST_HOTKEY },
        { "Ctrl+Up", HOST_CONFLICT_NONE },
        { "Ctrl+Home", HOST_CONFLICT_GUEST_HOTKEY },
        { "Space", HOST_CONFLICT_GUEST_HOTKEY }, { "F1", HOST_CONFLICT_GUEST_HOTKEY },
        { "Ctrl+P", HOST_CONFLICT_GUEST_HOTKEY }, { "P", HOST_CONFLICT_GUEST_KEY },
        { "Alt+P", HOST_CONFLICT_NONE },
        { "Ctrl+A", HOST_CONFLICT_GUEST_HOTKEY }, { "Ctrl+Z", HOST_CONFLICT_GUEST_HOTKEY },
        { "NumPlus", HOST_CONFLICT_GUEST_HOTKEY },
        { "Ctrl+NumMinus", HOST_CONFLICT_GUEST_HOTKEY },
        { "Alt+NumPlus", HOST_CONFLICT_NONE },
        { "F12", HOST_CONFLICT_ACTION }, { "Alt+Enter", HOST_CONFLICT_ACTION },
        { "Shift+F11", HOST_CONFLICT_NONE },
        { "Ctrl+Shift+F9", HOST_CONFLICT_REFUSED },
        { "Ctrl+Alt+Shift+F9", HOST_CONFLICT_REFUSED },
        { "Esc", HOST_CONFLICT_REFUSED }, { "Alt+Tab", HOST_CONFLICT_REFUSED },
        { "Alt+F4", HOST_CONFLICT_REFUSED }, { "none", HOST_CONFLICT_NONE },
    };
    char msg[200];
    int other;
    setup();
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        HostConflict c = host_action_check(TURBO, key(cases[i].keys), &other,
                                           msg, sizeof msg);
        CHECKF(c == cases[i].want, "%s: conflict %d, expected %d",
               cases[i].keys, (int)c, (int)cases[i].want);
        CHECKF((msg[0] != 0) == (c != HOST_CONFLICT_NONE), "%s: message '%s'",
               cases[i].keys, msg);
        CHECK((other >= 0) == (c == HOST_CONFLICT_ACTION));
    }
    CHECK(host_action_check(TURBO, host_bind_key(0x2A, 0), NULL, NULL, 0) ==
          HOST_CONFLICT_REFUSED);
    CHECK(host_action_check(FULL, key("F11"), &other, NULL, 0) ==
          HOST_CONFLICT_NONE && other == -1);
    /* The guest sees the key its --keymap turns this one into. */
    keymap_add(&g_map, 0x30, 0x1970);       /* B -> P */
    CHECK(host_action_check(TURBO, key("Ctrl+B"), NULL, NULL, 0) ==
          HOST_CONFLICT_GUEST_HOTKEY);
    keymap_add(&g_map, 0x44, 0x4100);       /* F10 -> F7 */
    CHECK(host_action_check(TURBO, key("F10"), NULL, NULL, 0) ==
          HOST_CONFLICT_GUEST_HOTKEY);
    keymap_add(&g_map, 0x31, 0x0B30);       /* N -> 0 */
    CHECK(host_action_check(TURBO, key("N"), NULL, NULL, 0) ==
          HOST_CONFLICT_GUEST_HOTKEY);

    /* Ctrl+letter goes by the character on the key: Q types A on AZERTY. */
    HostActionsEnv env;
    memset(&env, 0, sizeof env);
    env.guest_menu_keys = g_menu_keys;
    env.guest_menu_key_n = HOST_GUEST_MENU_KEYS;
    env.key_char = swapped_s;
    host_actions_init(&env);
    CHECK(host_action_register(&g_defs[TURBO], NULL, 0) == 0);
    CHECK(host_action_check(0, key("Ctrl+B"), NULL, NULL, 0) ==
          HOST_CONFLICT_GUEST_HOTKEY);
    CHECK(host_action_check(0, key("Ctrl+S"), NULL, NULL, 0) == HOST_CONFLICT_NONE);
}

/* No shortcut in g_ui_actions may be a key of the game by default. */
static void test_shipped_defaults(void)
{
    static const HostActionDef bad = DEF("bad", "F7, F4");
    static char src[400000], str[32][3][64];
    static HostActionDef def[32];
    char path[600];
    int n = 0;
    setup();
    g_game_defaults = 0;
    CHECK(host_action_register(&bad, NULL, 0) >= 0 && g_game_defaults == 2);

    snprintf(path, sizeof path, "%s", __FILE__);
    for (char *s = path; *s; s++) if (*s == '\\') *s = '/';
    char *cut = strstr(path, "tools/host_tests/");
    CHECK(cut != NULL);
    if (!cut) return;
    snprintf(cut, sizeof path - (size_t)(cut - path), "src/main.c");
    FILE *f = fopen(path, "rb");
    CHECKF(f != NULL, "cannot read %.200s", path);
    if (!f) return;
    src[fread(src, 1, sizeof src - 1, f)] = '\0';
    fclose(f);
    char *s = strstr(src, "HostActionDef g_ui_actions[] = {");
    char *end = s ? strstr(s, "\n};") : NULL;
    CHECK(s && end);
    if (!s || !end) return;
    setup();
    host_actions_init(&g_test_env);
    g_game_defaults = 0;
    while ((s = strstr(s, "\n    { ")) != NULL && s < end && n < 32) {
        int first = s[7] != '"';       /* HOST_ACTION_OVERLAY */
        s += 7;
        if (first) snprintf(str[n][0], sizeof str[n][0], "%s", HOST_ACTION_OVERLAY);
        for (int k = first; k < 3; k++) {
            s = strchr(s, '"') + 1;
            size_t len = strcspn(s, "\"");
            snprintf(str[n][k], sizeof str[n][k], "%.*s", (int)len, s);
            s += len + 1;
        }
        def[n].id = str[n][0];
        def[n].label = str[n][1];
        def[n].def = str[n][2];
        def[n].press = on_press;
        CHECKF(host_action_register(&def[n], g_err, sizeof g_err) == n,
               "%s", g_err);
        n++;
    }
    CHECKF(n >= 9, "found only %d actions", n);
    CHECK(host_action_find("turbo") >= 0 && host_action_find("pause") >= 0);
    CHECK(g_game_defaults == 0);
}

/* A --keymap from before the action existed keeps its key. */
static void test_keymap_first(void)
{
    static const HostActionDef late = {
        "late", "late label", "F10, Ctrl+F6", on_press, on_release,
        (void *)"late", 0
    };
    setup();
    keymap_add(&g_map, 0x44, 0x1C0D);           /* F10 -> Enter */
    keymap_add(&g_map, 0x57, 0x1C0D);           /* F11, an old default */
    int i = host_action_register(&late, g_err, sizeof g_err);
    CHECK(i == COUNT && bound(i, "Ctrl+F6") && host_action_is_default(i));
    CHECK(host_actions_match(key("F10")) == -1 && !down("F10"));
    CHECK(host_actions_match(key("F11")) == FULL);
    CHECK(host_action_assign(i, 0, key("F10"), g_err, sizeof g_err) == 0);
    CHECK(host_actions_match(key("F10")) == i);
    CHECK(host_action_reset(i, g_err, sizeof g_err) == 0 && bound(i, "Ctrl+F6"));

    /* An entry for UP covers the arrow key, one for SCROLLLOCK not Pause. */
    static const HostActionDef keys[] = {
        { "late_pause", "p", "Pause", on_press, on_release, (void *)"p", 0 },
        { "late_up", "u", "Ctrl+Up", on_press, on_release, (void *)"u", 0 }
    };
    setup();
    keymap_add(&g_map, 0x46, 0x1E61);           /* Scroll Lock -> a */
    keymap_add(&g_map, 0x48, 0x1E61);           /* Up -> a */
    i = host_action_register(&keys[0], g_err, sizeof g_err);
    CHECK(i >= 0 && bound(i, "Pause"));
    i = host_action_register(&keys[1], g_err, sizeof g_err);
    CHECK(i >= 0 && host_action_binding(i, 0).kind == HOST_BIND_NONE);
}

static void test_assign(void)
{
    setup();
    /* Taking a key leaves its owner with the rest. */
    CHECK(host_action_assign(TURBO, 0, key("F11"), g_err, sizeof g_err) == 0);
    CHECK(bound(TURBO, "F11") && bound(FULL, "Alt+Enter"));
    CHECK(!host_action_is_default(FULL) && host_action_is_default(SHOT));
    /* A default that is in use stays there, and reset says so. */
    CHECK(host_action_reset(FULL, g_err, sizeof g_err) == 1);
    CHECK(strstr(g_err, "F11 stays with: turbo label") != NULL);
    CHECK(bound(FULL, "Alt+Enter"));
    /* Once it is free again the default comes back by itself. */
    CHECK(host_action_reset(TURBO, g_err, sizeof g_err) == 0);
    CHECK(bound(FULL, "F11, Alt+Enter") && host_action_is_default(FULL));

    CHECK(host_action_assign(FULL, 1, key("F11"), g_err, sizeof g_err) == 0);
    CHECK(bound(FULL, "F11"));
    CHECK(host_action_assign(FULL, 0, key("none"), g_err, sizeof g_err) == 0);
    CHECK(bound(FULL, "none") && host_actions_match(key("F11")) == -1);
    CHECK(host_actions_reset_all(g_err, sizeof g_err) == 0);
    CHECK(bound(FULL, "F11, Alt+Enter"));

    CHECK(host_action_assign(TURBO, 0, key("Esc"), g_err, sizeof g_err) == -1);
    CHECK(host_action_assign(TURBO, 2, key("F5"), g_err, sizeof g_err) == -1);
    CHECK(host_action_assign(COUNT, 0, key("F5"), g_err, sizeof g_err) == -1);
    CHECK(bound(TURBO, "none"));

    /* No binding can take away the way back to the settings. */
    CHECK(host_action_assign(OVERLAY, 0, key("none"), g_err, sizeof g_err) == 0);
    CHECK(host_action_assign(SHOT, 0, key("F9"), g_err, sizeof g_err) == 0);
    CHECK(host_actions_match(key("F9")) == SHOT);
    CHECK(host_actions_match(key("Ctrl+Shift+F9")) == OVERLAY);
}

static void test_capture(void)
{
    const HostCapture *c = host_capture();
    setup();
    CHECK(host_capture_start(COUNT, 0) == -1 && c->state == HOST_CAPTURE_OFF);

    /* The Enter that started it is still down; then a free chord. */
    CHECK(host_capture_start(TURBO, 0) == 0 && c->state == HOST_CAPTURE_LISTEN);
    CHECK(repeat("Enter") && up("Enter") && c->state == HOST_CAPTURE_LISTEN);
    modifier(0x1D, CTRL, 1);
    modifier(0x2A, CTRL | SHIFT, 1);
    CHECK(c->state == HOST_CAPTURE_LISTEN && c->mods == (CTRL | SHIFT));
    CHECK(!c->error);
    CHECK(down("Ctrl+Shift+F5") && c->state == HOST_CAPTURE_OFF && c->saved);
    CHECK(bound(TURBO, "Ctrl+Shift+F5") && !up("F5"));
    CHECK(log_is(""));                  /* the new shortcut did not fire */

    /* Esc keeps the old binding. */
    host_capture_start(TURBO, 0);
    CHECK(down("Esc") && c->state == HOST_CAPTURE_OFF && !c->saved && !c->error);
    CHECK(bound(TURBO, "Ctrl+Shift+F5"));

    /* Keys that cannot be used say why, and it goes on listening. */
    host_capture_start(TURBO, 0);
    modifier(0x3A, 0, 1);               /* Caps Lock */
    CHECK(c->state == HOST_CAPTURE_LISTEN && c->error && c->message[0]);
    CHECK(down("Ctrl+Shift+F9") && c->state == HOST_CAPTURE_LISTEN && c->error);

    /* Volume Up on Win32, and a key SDL reports without a scan code. */
    host_actions_key(host_bind_key(HOST_KEY_EXT | 0x30, 0), 1, 0);
    CHECK(c->state == HOST_CAPTURE_LISTEN && c->error &&
          strstr(c->message, "cannot use this key") != NULL);
    CHECK(down("Ctrl+Shift+F9"));
    host_actions_key(host_bind_key(0, 0), 1, 0);
    CHECK(c->state == HOST_CAPTURE_LISTEN && c->error &&
          strstr(c->message, "cannot use this key") != NULL);
    CHECK(host_action_assign(TURBO, 0, host_bind_key(0x73, 0), g_err,
                             sizeof g_err) == -1);
    CHECK(bound(TURBO, "Ctrl+Shift+F5"));

    /* Another action has it: nothing changes until Enter. */
    CHECK(down("F11") && c->state == HOST_CAPTURE_ASK && !c->error);
    CHECK(c->conflict == HOST_CONFLICT_ACTION);
    CHECK(strstr(c->message, "fullscreen label") != NULL);
    CHECK(bound(FULL, "F11, Alt+Enter") && bound(TURBO, "Ctrl+Shift+F5"));
    CHECK(repeat("F11") && up("F11") && down("T") && c->state == HOST_CAPTURE_ASK);
    CHECK(down("Esc") && c->state == HOST_CAPTURE_OFF);
    CHECK(bound(FULL, "F11, Alt+Enter") && bound(TURBO, "Ctrl+Shift+F5"));

    host_capture_start(TURBO, 0);
    CHECK(down("F11") && up("F11") && down("Enter") && c->saved);
    CHECK(bound(FULL, "Alt+Enter") && bound(TURBO, "F11"));

    /* Enter itself: its own repeat must not confirm it. */
    host_capture_start(TURBO, 1);
    CHECK(down("Enter") && c->conflict == HOST_CONFLICT_GUEST_HOTKEY);
    CHECK(repeat("Enter") && up("Enter") && c->state == HOST_CAPTURE_ASK);
    host_capture_accept();
    CHECK(c->state == HOST_CAPTURE_OFF && bound(TURBO, "F11, Enter"));

    /* Losing focus or closing the page cancels. */
    host_capture_start(TURBO, 0);
    down("T");
    host_actions_release_all();
    CHECK(c->state == HOST_CAPTURE_OFF && !c->saved);
    CHECK(bound(TURBO, "F11, Enter") && log_is(""));
}

static void test_file(void)
{
    static const struct { const char *text, *want; } broken[] = {
        { "profile = default\n", "missing version" },
        { "version = 2\n[default]\n", "line 1: written by a newer version" },
        { "version = one\n", "bad version" },
        { "version = 1\n[default]\nscreenshot F5\n", "line 3: expected name = value" },
        { "version = 1\ncolor = 3\n", "unknown setting" },
        { "version = 1\n[a\n", "expected [profile name]" },
        { "version = 1\n[a/b]\n", "bad profile name" },
        { "version = 1\n[a]\n[A]\n", "duplicate profile" },
        { "[default]\n", "missing version" },
    };
    char msg[256];
    remove(FILE_NAME);
    remove(FILE_NAME ".bad");
    setup();
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 0 && !g_err[0]);
    CHECK(!file_has(FILE_NAME, ""));            /* reading never creates it */

    CHECK(host_action_assign(TURBO, 0, key("F5"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "version = 1\nprofile = default\n"));
    CHECK(file_has(FILE_NAME, "[default]\nturbo = F5\n"));
    CHECK(host_profile_create("One hand", g_err, sizeof g_err) == 0);
    CHECK(host_action_assign(SHOT, 0, key("Ctrl+Comma"), g_err, sizeof g_err) == 0);
    CHECK(host_action_assign(OVERLAY, 0, key("none"), g_err, sizeof g_err) == 0);

    setup();
    CHECK(bound(TURBO, "none"));
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 0);
    CHECK(host_profile_count() == 2 && host_profile_active() == 1);
    CHECK(!strcmp(host_profile_name(1), "One hand") && !host_profile_name(2));
    CHECK(bound(TURBO, "F5") && bound(SHOT, "Ctrl+Comma") && bound(OVERLAY, "none"));
    CHECK(host_profile_select(0, g_err, sizeof g_err) == 0);
    CHECK(bound(TURBO, "F5") && bound(SHOT, "F12") && bound(OVERLAY, "F9"));

    CHECK(host_profile_create("one HAND", g_err, sizeof g_err) == -1);
    CHECK(strstr(g_err, "already exists") != NULL);
    CHECK(host_profile_create("", g_err, sizeof g_err) == -1);
    CHECK(host_profile_create("a]b", g_err, sizeof g_err) == -1);
    CHECK(host_profile_create("abcdefghijklmnopqrstuvwxy", g_err, sizeof g_err) == -1);
    CHECK(host_profile_delete(0, g_err, sizeof g_err) == -1);
    CHECK(host_profile_select(1, g_err, sizeof g_err) == 0);
    CHECK(host_profile_delete(1, g_err, sizeof g_err) == 0);
    CHECK(host_profile_count() == 1 && host_profile_active() == 0);
    CHECK(!file_has(FILE_NAME, "One hand"));
    for (int i = 1; i < HOST_PROFILES_MAX; i++) {
        snprintf(msg, sizeof msg, "p%d", i);
        CHECK(host_profile_create(msg, g_err, sizeof g_err) == 0);
    }
    CHECK(host_profile_create("more", g_err, sizeof g_err) == -1);

    /* Hand edits: bad entries are skipped and named, the rest applies, and
     * actions this build does not know are kept. */
    write_file("\xEF\xBB\xBF# mine\r\nversion = 1\r\n\r\n[default]\r\n"
               "screenshot = F99\r\nfuture_thing = wheel:A\r\n"
               "turbo = F11\r\nscreenshot_copy = F11\r\n");
    setup();
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 1);
    CHECK(strstr(g_err, "screenshot: cannot use 'F99'") != NULL);
    CHECK(bound(SHOT, "F12") && bound(FULL, "Alt+Enter"));
    /* Two actions with one key: the first registered keeps it. */
    CHECK(bound(COPY, "F11") && bound(TURBO, "none"));
    CHECK(host_action_assign(TURBO, 0, key("F5"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "future_thing = wheel:A\n"));

    /* Parts this build does not know are skipped one by one, take no slot and
     * survive edits; only those that look like keys are reported. */
    write_file("version = 1\n[default]\nfullscreen = Wheel:Up, F1, Wheel:X, F2\n"
               "screenshot = none, Wheel:Y\n");
    setup();
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 0 && !g_err[0]);
    CHECK(bound(FULL, "F1, F2") && bound(SHOT, "none"));
    CHECK(host_action_assign(FULL, 1, key("F3"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "fullscreen = F1, F3, Wheel:Up, Wheel:X\n"));
    /* Losing its last key to another action, and getting the defaults back. */
    CHECK(host_action_assign(FULL, 1, key("none"), g_err, sizeof g_err) == 0);
    CHECK(host_action_assign(TURBO, 0, key("F1"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "fullscreen = none, Wheel:Up, Wheel:X\n"));
    CHECK(host_action_assign(FULL, 0, key("F11"), g_err, sizeof g_err) == 0);
    CHECK(host_action_assign(FULL, 1, key("Alt+Enter"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "fullscreen = F11, Alt+Enter, Wheel:Up, Wheel:X\n"));
    CHECK(host_action_reset(FULL, g_err, sizeof g_err) == 0);
    CHECK(!file_has(FILE_NAME, "fullscreen"));

    write_file("version = 1\n[default]\nfullscreen = F99, F1\n");
    setup();
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 1);
    CHECK(strstr(g_err, "fullscreen: cannot use 'F99'") && bound(FULL, "F1"));
    CHECK(host_action_assign(FULL, 1, key("F2"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "fullscreen = F1, F2, F99\n"));

    write_file("version = 1\nprofile = gone\n[default]\nturbo = F5\n");
    setup();
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 1);
    CHECK(strstr(g_err, "no profile named 'gone'") && bound(TURBO, "F5"));

    /* An unusable file: defaults, a clear message, and a copy is kept. */
    for (size_t i = 0; i < sizeof broken / sizeof broken[0]; i++) {
        write_file(broken[i].text);
        setup();
        CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == -1);
        CHECKF(strstr(g_err, broken[i].want) != NULL, "case %d: '%.200s'", (int)i, g_err);
        CHECK(bound(TURBO, "none") && host_profile_count() == 1);
        CHECK(file_has(FILE_NAME, broken[i].text));
    }
    CHECK(host_action_assign(TURBO, 0, key("F5"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME ".bad", "[default]\n") &&
          file_has(FILE_NAME, "turbo = F5\n"));

    /* The damaged file may be gone by the time a change is saved. */
    write_file("junk\n");
    setup();
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == -1);
    remove(FILE_NAME);
    CHECK(host_action_assign(TURBO, 0, key("F5"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "turbo = F5\n"));

    /* A file that is there but cannot be opened is kept too.  A directory
     * stands in for one that is locked. */
    remove(FILE_NAME);
    remove(FILE_NAME ".bad");
    CHECK(make_dir(FILE_NAME) == 0);
    setup();
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == -1);
    CHECK(host_action_assign(TURBO, 0, key("F5"), g_err, sizeof g_err) == 0);
    CHECK(file_has(FILE_NAME, "turbo = F5\n"));
    CHECK(remove_dir(FILE_NAME ".bad") == 0);

    /* A failed save changes nothing. */
    setup();
    CHECK(host_profiles_load("no_such_dir/x.ini", g_err, sizeof g_err) == 0);
    host_capture_start(TURBO, 0);
    CHECK(down("F13") && host_capture()->error && !host_capture()->saved);
    CHECK(strstr(host_capture()->message, "cannot write") != NULL);
    CHECK(bound(TURBO, "none"));
}

static int pad(HostPadButton b, int is_down)
{
    return host_actions_key(host_bind_pad(b), is_down, 0);
}

/* Gamepad buttons have a slot of their own. */
static void test_gamepad(void)
{
    static const HostActionDef menu = DEF("menu", "F5, Pad:Start");
    static const HostActionDef clash = DEF("clash", "Pad:Start");
    static const HostActionDef two = DEF("two", "Pad:A, Pad:B");
    static const HostActionDef dpad = DEF("dpad", "Pad:Up");
    const HostCapture *c = host_capture();
    remove(FILE_NAME);
    setup();
    int m = host_action_register(&menu, g_err, sizeof g_err);
    CHECK(m == COUNT && bound(m, "F5, Pad:Start"));
    CHECK(host_action_register(&clash, g_err, sizeof g_err) < 0);
    CHECK(strstr(g_err, "Pad:Start belongs to 'menu'") != NULL);
    CHECK(host_action_register(&two, NULL, 0) < 0);
    CHECK(host_action_register(&dpad, NULL, 0) < 0);
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 0);

    /* It does the same as the key, and the last one up releases. */
    CHECK(pad(HOST_PAD_START, 1) && pad(HOST_PAD_START, 0));
    CHECK(log_is("+menu -menu ") && !pad(HOST_PAD_A, 1));
    CHECK(pad(HOST_PAD_START, 1) && down("F5") && pad(HOST_PAD_START, 0));
    CHECK(log_is("+menu ") && up("F5") && log_is("-menu "));
    /* Button 1 is not the key with scan code 1. */
    CHECK(host_action_assign(TURBO, 2, host_bind_pad(HOST_PAD_A), g_err,
                             sizeof g_err) == 0);
    CHECK(pad(HOST_PAD_A, 1) && !up("Esc") && pad(HOST_PAD_A, 0));
    CHECK(log_is("+turbo -turbo "));
    CHECK(file_has(FILE_NAME, "turbo = none, Pad:A\n"));

    /* Each slot takes its own kind. */
    CHECK(host_action_assign(TURBO, 0, host_bind_pad(HOST_PAD_X), NULL, 0) == -1);
    CHECK(host_action_assign(TURBO, 2, key("F6"), NULL, 0) == -1);
    CHECK(host_action_check(TURBO, host_bind_pad(HOST_PAD_LEFT), NULL, NULL, 0) ==
          HOST_CONFLICT_REFUSED);
    CHECK(host_action_check(TURBO, host_bind_pad(HOST_PAD_START), NULL, NULL, 0) ==
          HOST_CONFLICT_ACTION);
    CHECK(host_action_check(TURBO, host_bind_pad(HOST_PAD_X), NULL, NULL, 0) ==
          HOST_CONFLICT_NONE);

    /* Capture for the gamepad slot. */
    CHECK(host_capture_start(TURBO, 2) == 0);
    CHECK(down("F7") && c->state == HOST_CAPTURE_LISTEN && c->error);
    CHECK(pad(HOST_PAD_UP, 1) && c->state == HOST_CAPTURE_OFF && !c->saved);
    host_capture_start(TURBO, 2);
    CHECK(pad(HOST_PAD_B, 1) && c->saved && bound(TURBO, "Pad:B"));
    host_capture_start(TURBO, 2);
    CHECK(pad(HOST_PAD_START, 1) && c->state == HOST_CAPTURE_ASK);
    CHECK(pad(HOST_PAD_B, 1) && c->state == HOST_CAPTURE_OFF && !c->saved);
    CHECK(bound(m, "F5, Pad:Start") && bound(TURBO, "Pad:B"));
    host_capture_start(TURBO, 2);
    CHECK(pad(HOST_PAD_START, 1) && pad(HOST_PAD_X, 1) && pad(HOST_PAD_A, 1));
    CHECK(c->saved && bound(m, "F5") && bound(TURBO, "Pad:Start"));
    CHECK(file_has(FILE_NAME, "menu = F5, Pad:none\n"));
    host_capture_start(TURBO, 2);
    CHECK(down("Esc") && c->state == HOST_CAPTURE_OFF && !c->saved);
    /* And for a key slot: only B does something, it cancels. */
    host_capture_start(TURBO, 0);
    CHECK(pad(HOST_PAD_X, 1) && c->state == HOST_CAPTURE_LISTEN);
    CHECK(pad(HOST_PAD_B, 1) && c->state == HOST_CAPTURE_OFF);

    /* Read back, and with the defaults again. */
    setup();
    host_action_register(&menu, NULL, 0);
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 0 && !g_err[0]);
    CHECK(bound(m, "F5") && bound(TURBO, "Pad:Start"));
    CHECK(!host_action_is_default(m));
    CHECK(host_action_reset(TURBO, NULL, 0) == 0);
    CHECK(host_action_reset(m, NULL, 0) == 0 && bound(m, "F5, Pad:Start"));

    /* A file from before gamepads leaves the button its default, and one that
     * names only a button leaves the keys. */
    write_file("version = 1\n[default]\nmenu = F6\nscreenshot = Pad:Y\n");
    setup();
    host_action_register(&menu, NULL, 0);
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 0 && !g_err[0]);
    CHECK(bound(m, "F6, Pad:Start") && bound(SHOT, "F12, Pad:Y"));
}

/* The middle and side buttons are shortcuts like keys; left and right never are. */
static void test_mouse_buttons(void)
{
    HostBinding b, middle = host_bind_mouse(HOST_MOUSE_MIDDLE);
    char buf[48];
    CHECK(host_binding_parse("mouse: middle", &b) == 0 && host_binding_equal(b, middle));
    CHECK(!strcmp(host_binding_text(middle, buf, sizeof buf), "Mouse:Middle"));
    CHECK(!strcmp(host_binding_label(host_bind_mouse(HOST_MOUSE_FORWARD), buf, sizeof buf),
                  "Mouse:Forward"));
    static const char *const bad[] = { "Mouse:Left", "Mouse:Right", "Mouse:", "Mouse:none",
                                       "Ctrl+Mouse:Middle" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECKF(host_binding_parse(bad[i], &b) == -1, "'%s' was accepted", bad[i]);
    for (int i = -1; i < 7; i++)
        CHECK((host_bind_mouse(i).kind == HOST_BIND_MOUSE) == (i >= 2 && i <= 4));

    write_file("version = 1\n[default]\noverlay = F9, Mouse:Middle\n"
               "turbo = Mouse:Left, Mouse:Back\nscreenshot = Mouse:Right\n");
    setup();
    host_actions_key(middle, 1, 0);         /* nothing has it without the file */
    CHECK(!g_log[0]);
    CHECK(host_profiles_load(FILE_NAME, g_err, sizeof g_err) == 0);
    CHECK(bound(OVERLAY, "F9, Mouse:Middle") && bound(TURBO, "Mouse:Back") &&
          bound(SHOT, "F12"));

    /* One press, one release, also when the focus goes in between. */
    b = host_bind_mouse(HOST_MOUSE_BACK);
    g_log[0] = '\0';
    CHECK(host_actions_key(b, 1, 0) == 1 && host_actions_key(b, 0, 0) == 1);
    CHECK(host_actions_key(b, 1, 0) == 1);
    host_actions_release_all();
    CHECK(host_actions_key(b, 0, 0) == 0 && !strcmp(g_log, "+turbo -turbo +turbo -turbo "));

    /* Assigning: a key slot takes it, a gamepad slot does not. */
    CHECK(host_capture_start(SHOT, HOST_ACTION_PAD_SLOT) == 0);
    host_actions_key(middle, 1, 0);
    CHECK(host_capture()->state == HOST_CAPTURE_LISTEN && host_capture()->error);
    host_capture_cancel();
    CHECK(host_capture_start(SHOT, 1) == 0);
    host_actions_key(host_bind_mouse(HOST_MOUSE_FORWARD), 1, 0);
    CHECK(bound(SHOT, "F12, Mouse:Forward"));
    CHECK(host_capture_start(SHOT, 1) == 0);
    host_actions_key(middle, 1, 0);         /* taken: ask, and the mouse cannot answer */
    host_actions_key(middle, 1, 0);
    CHECK(host_capture()->state == HOST_CAPTURE_ASK);
    host_capture_accept();
    CHECK(bound(SHOT, "F12, Mouse:Middle") && bound(OVERLAY, "F9"));
    CHECK(file_has(FILE_NAME, "screenshot = F12, Mouse:Middle"));
}

int main(void)
{
    test_text();
    test_register();
    test_dispatch();
    test_conflicts();
    test_shipped_defaults();
    test_keymap_first();
    test_assign();
    test_capture();
    test_file();
    test_gamepad();
    test_mouse_buttons();
    return ht_finish("host_actions_test");
}
