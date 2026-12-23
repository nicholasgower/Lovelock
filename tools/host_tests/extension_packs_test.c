/*
 * extension_packs_test.c - extension packs: the sample pack, damaged, hostile and
 * incompatible ones, on and off, and the page by keyboard and mouse.
 *
 * host-test-sources: src/recomp/host/extension_packs.c src/recomp/host/page_packs.c
 * host-test-sources: src/recomp/host/reference_entries.c src/recomp/host/host_actions.c
 * host-test-sources: src/recomp/host/host_gamepad.c src/recomp/host/host_pointer.c
 * host-test-sources: src/recomp/host/device_volumes.c src/recomp/host/host_path.c
 * host-test-sources: src/recomp/host/host_palette.c src/recomp/host_ui.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_settings.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#ifndef _WIN32
#define _DEFAULT_SOURCE         /* symlink() */
#endif
#include "host_test.h"
#include "layout_audit.h"
#include "speaks.h"
#include "recomp/host/extension_packs.h"
#include "recomp/host/host_path.h"
#include "recomp/host/page_packs.h"
#define host_apply_extensions stub_extensions
#include "settings_stubs.h"
#undef host_apply_extensions
#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif

#define DIR_ "extensions"
static const char PREFS[] = "packs.ini";
static HostUi g_ui;
static char g_log[8192];

int host_apply_extensions(const HostSettingValue *v, char *err, size_t errsz)
{
    (void)err; (void)errsz;
    packs_set_enabled(v->text);
    return 0;
}

static void on_log(const char *line)
{
    strncat(g_log, line, sizeof g_log - strlen(g_log) - 2);
    strcat(g_log, "\n");
}

static void press(void *user) { (void)user; }
static const HostActionDef g_defs[] = {
    { "overlay", "Open or close the menu", "F9", press, NULL, NULL, 1 },
    { "pause", "Pause or resume", "Pause", press, NULL, NULL, 0 },
    { "quick_save_1", "Quick-save to slot 1", "Ctrl+1, Pad:Y", press, NULL, NULL, 0 },
    { "quick_load_1", "Quick-load slot 1", "Ctrl+Shift+1", press, NULL, NULL, 0 },
};

/* ---- making packs ------------------------------------------------------- */

static int drop(void *user, const char *name)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", (const char *)user, name);
    HostStat st;
    if (host_stat(path, &st) && st.kind == HOST_PATH_DIR && !st.is_link)
        host_list_dir(path, drop, path);
#ifdef _WIN32
    wchar_t wide[600];
    if (!host_remove(path) && host_path_wide(path, wide, 600)) _wrmdir(wide);
#else
    if (unlink(path) != 0) rmdir(path);
#endif
    return 0;
}

static void clean(void)
{
    host_list_dir(DIR_, drop, (void *)DIR_);
    host_mkdir(DIR_);
}

static void put_n(const char *id, const char *file, const char *text, size_t n)
{
    char path[600];
    snprintf(path, sizeof path, DIR_ "/%s", id);
    host_mkdir(path);
    snprintf(path, sizeof path, DIR_ "/%s/%s", id, file);
    FILE *f = host_fopen(path, "wb");
    CHECKF(f != NULL, "cannot write %.200s", path);
    if (!f) return;
    fwrite(text, 1, n, f);
    fclose(f);
}
static void put(const char *id, const char *file, const char *text)
{
    put_n(id, file, text, strlen(text));
}

#define HEAD "format = 1\nname = N\nversion = 1\nauthor = A\n"
#define GUIDE HEAD "capabilities = guide\nguide = g.txt\n"
#define KEYS HEAD "capabilities = shortcuts\nshortcuts = k.ini\n"
#define PICTURE HEAD "capabilities = picture\npicture = p.ini\n"
#define TOPIC "[a]\ntitle = T\ntext = Body\n"

/* The only pack there is. */
static const Pack *one(const char *manifest, const char *file, const char *text)
{
    clean();
    if (manifest) put("p", "pack.ini", manifest);
    if (file) put("p", file, text);
    g_log[0] = '\0';
    packs_scan();
    CHECK(packs_count() == 1);
    return packs_get(0);
}

/* Every refusal gives its reason, logs it, and leaves nothing to turn on. */
static void refused(const char *manifest, const char *file, const char *text,
                    PackState state, const char *why)
{
    char list[1024];
    const Pack *p = one(manifest, file, text);
    CHECKF(p->state == state && strstr(p->why, why), "want \"%.80s\", got %d \"%.120s\"", why,
           (int)p->state, p->why);
    CHECKF(strstr(g_log, why), "not logged: %s", why);
    packs_enabled_with(0, 1, list, sizeof list);
    CHECK(!list[0] && !p->on && !p->topics);
}

static void copy_sample(const char *id)
{
    static const char *const files[] = { "pack.ini", "guide.txt", "shortcuts.ini",
                                         "picture.ini" };
    static char buf[PACK_FILE_MAX];
    for (int i = 0; i < 4; i++) {
        char path[1200];
        /* From work/host_ui_test/run/<test>, where tools/host_ui_test.py runs this. */
        snprintf(path, sizeof path, "../../../../extras/extensions/evening/%s", files[i]);
        FILE *f = host_fopen(path, "rb");
        CHECKF(f != NULL, "no sample file %.200s", path);
        if (!f) continue;
        put_n(id, files[i], buf, fread(buf, 1, sizeof buf, f));
        fclose(f);
    }
}

/* ---- tests -------------------------------------------------------------- */

static void test_none(void)
{
    int own = host_reference_count();
    packs_init("", on_log);
    packs_scan();
    CHECK(packs_count() == 0 && !packs_get(0));
    char dir[HOST_PATH_MAX];
    host_path_abs("no_such_folder", dir, sizeof dir);
    packs_init(dir, on_log);
    packs_scan();
    CHECK(packs_count() == 0 && !g_log[0] && host_path_kind(dir) == HOST_PATH_ABSENT);
    host_path_abs(DIR_, dir, sizeof dir);
    packs_init(dir, on_log);
    clean();
    /* Not packs: a plain file and a hidden folder. */
    FILE *f = host_fopen(DIR_ "/pack.zip", "wb");
    if (f) fclose(f);
    host_mkdir(DIR_ "/.hidden");
    packs_scan();
    CHECK(packs_count() == 0 && !g_log[0] && host_reference_count() == own);
}

static void test_sample(void)
{
    char list[1024], body[HOST_REFERENCE_BODY_MAX], err[300];
    int own = host_reference_count();
    clean();
    copy_sample("evening");
    packs_scan();
    const Pack *p = packs_get(0);
    CHECKF(p && p->state == PACK_OK, "sample: %.200s", p ? p->why : "missing");
    if (!p || p->state != PACK_OK) return;
    CHECK(!strcmp(p->name, "Evening planet") && !strcmp(p->author, "Lovelock"));
    CHECK(p->caps == (PACK_GUIDE | PACK_SHORTCUTS | PACK_PICTURE));
    CHECK(p->topics == 1 && p->shortcuts == 2);
    CHECK(p->picture[0] == 2 && p->picture[1] == 1 && p->picture[2] == -1);
    CHECK(packs_picture_setting(0) == HOST_UI_SET_DISPLAY_FILTER);
    /* New: off, and nothing of it can be used. */
    CHECK(!p->on && !p->changed && host_reference_count() == own);
    CHECK(packs_use_shortcuts(0, err, sizeof err) == -1 && host_profile_count() == 1);

    packs_enabled_with(0, 1, list, sizeof list);
    CHECK(!strncmp(list, "evening:", 8) && strlen(list) == 16);
    packs_set_enabled(list);
    CHECK(p->on && host_reference_count() == own + 1);
    int t = host_reference_find("pack.evening.evening");
    CHECK(t == own && host_reference_entry(t)->category == HOST_REF_PACKS);
    CHECK(!strcmp(host_reference_title(t), "A quiet evening"));
    host_reference_body(t, body, sizeof body);
    CHECKF(strstr(body, "Extension pack: Evening planet\n\nThis topic") &&
           strstr(body, "stop time (Pause), look") && strstr(body, "\n\nSave now"),
           "body: %.200s", body);
    int hit[4];
    CHECK(host_reference_search("sample crt", hit, 4) == 1 && hit[0] == t);

    CHECK(packs_use_shortcuts(0, err, sizeof err) == 0);
    CHECK(host_profile_active() == 1 && !strcmp(host_profile_name(1), "Evening"));
    int save = host_action_find("quick_save_1");
    CHECK(!strcmp(host_action_text(save, body, sizeof body),
                  "Ctrl+1, Ctrl+F11, Pad:Y"));      /* it names no gamepad button */
    CHECK(host_action_is_default(host_action_find("pause")));
    /* Again: the player's changes to the profile stay. */
    CHECK(host_action_reset(save, err, sizeof err) == 0);
    host_profile_select(0, err, sizeof err);
    CHECK(packs_use_shortcuts(0, err, sizeof err) == 1 && host_profile_active() == 1);
    CHECK(host_profile_count() == 2 && host_action_is_default(save));
    host_profile_delete(1, err, sizeof err);

    /* On also after a new start; off again; gone. */
    packs_scan();
    CHECK(packs_get(0)->on && host_reference_count() == own + 1);
    packs_set_enabled("none");
    CHECK(!packs_get(0)->on && host_reference_count() == own);
    packs_set_enabled(list);
    /* Changed files, or another pack under this name, start off. */
    put("evening", "picture.ini", "display_filter = sharp\n");
    packs_scan();
    CHECK(!packs_get(0)->on && packs_get(0)->changed && host_reference_count() == own);
    CHECK(strstr(g_log, "'evening' is off: its files have changed") != NULL);
    clean();
    packs_scan();
    CHECK(packs_count() == 0 && host_reference_count() == own);
    packs_set_enabled("");
}

static void test_damaged(void)
{
    refused(NULL, "readme.txt", "x", PACK_BAD, "pack.ini: This file is missing");
    refused("", NULL, NULL, PACK_BAD, "It needs format");
    refused("name = N\n", NULL, NULL, PACK_BAD, "line 1: The first line must be format");
    refused("format = x\n", NULL, NULL, PACK_BAD, "not a format number");
    refused("format = 1\nformat = 1\n", NULL, NULL, PACK_BAD, "line 2: This is there twice");
    refused(HEAD, NULL, NULL, PACK_BAD, "It needs format");
    refused("format = 1\nname = N\nname = M\n", NULL, NULL, PACK_BAD, "line 3");
    refused("format = 1\nname =\n", NULL, NULL, PACK_BAD, "This is empty");
    refused("format = 1\nname = 123456789012345678901234567890123\n", NULL, NULL, PACK_BAD,
            "Longer than 32");
    refused("format = 1\nhello\n", NULL, NULL, PACK_BAD, "Expected name = value");
    refused("format = 1\n[x\n", NULL, NULL, PACK_BAD, "Expected [name]");
    refused(GUIDE, NULL, NULL, PACK_BAD, "g.txt: This file is missing");
    refused(HEAD "capabilities = guide\n", NULL, NULL, PACK_BAD, "'guide' must have a file");
    refused(HEAD "capabilities = guide\nguide = g.txt\npicture = p.ini\n", "g.txt", TOPIC,
            PACK_BAD, "'picture' must have a file");
    refused(GUIDE, "g.txt", "", PACK_BAD, "g.txt: This is empty");
    refused(GUIDE, "g.txt", "title = T\n", PACK_BAD, "Expected [name]");
    refused(GUIDE, "g.txt", "[a]\ntitle = T\n", PACK_BAD, "Topic 'a' has no title or text");
    refused(GUIDE, "g.txt", "[a]\ntext = T\n[b]\n", PACK_BAD, "Topic 'a'");
    refused(GUIDE, "g.txt", TOPIC TOPIC, PACK_BAD, "line 4: This is there twice");
    refused(GUIDE, "g.txt", "[A b]\n", PACK_BAD, "Use small letters");
    refused(GUIDE, "g.txt", "[a]\nbody = x\n", PACK_BAD, "'body' is not known");
    refused(KEYS, "k.ini", "profile = K\n", PACK_BAD, "There are no shortcuts");
    refused(KEYS, "k.ini", "pause = F10\n", PACK_BAD, "profile: Use 1 to 24");
    refused(KEYS, "k.ini", "profile = K\npause = Banana\n", PACK_BAD, "pause: Cannot use");
    refused(KEYS, "k.ini", "profile = K\npause = F10, F11, F12\n", PACK_BAD, "Cannot use 'F12'");
    refused(KEYS, "k.ini", "profile = K\npause = F10\npause = F11\n", PACK_BAD, "twice");
    refused(KEYS, "k.ini", "profile = K\npause = F10\noverlay = F10\n", PACK_BAD,
            "'F10' is there twice");
    refused(PICTURE, "p.ini", "# nothing\n", PACK_BAD, "p.ini: This is empty");
    refused(PICTURE, "p.ini", "display_filter = neon\n", PACK_BAD, "'neon' is not known");
    refused(PICTURE, "p.ini", "display_filter = crt\ndisplay_filter = crt\n", PACK_BAD, "twice");

    /* Unusual but fine: a byte order mark, CRLF, comments, a file in a folder. */
    clean();
    put("p", "pack.ini", "\xEF\xBB\xBF# c\r\nformat = 1\r\nname = \xC3\x96kologie\r\n"
        "version = 1\r\nauthor = A\r\ncapabilities = guide\r\nguide = text/g.txt\r\n");
    host_mkdir(DIR_ "/p/text");
    put("p", "text/g.txt", "; c\r\n[a]\r\ntitle = T\r\ntext = 1 # 2 = 3");
    packs_scan();
    CHECKF(packs_get(0)->state == PACK_OK, "%.200s", packs_get(0)->why);
}

static void test_incompatible(void)
{
    refused("format = 2\nsomething new\n", NULL, NULL, PACK_INCOMPATIBLE,
            "line 1: This needs a newer Lovelock (2)");
    refused("format = 99999999999999999999\n", NULL, NULL, PACK_INCOMPATIBLE, "newer");
    refused(HEAD "capabilities = guide, scripts\n", NULL, NULL, PACK_INCOMPATIBLE, "(scripts)");
    refused(HEAD "capabilities = guide,,\n", NULL, NULL, PACK_INCOMPATIBLE, "newer");
    refused("format = 1\nlicence = x\n", NULL, NULL, PACK_BAD, "'licence' is not known");
    refused(KEYS, "k.ini", "profile = K\nfly = F10\n", PACK_BAD, "no function 'fly'");
}

static void test_hostile(void)
{
    static const char *const paths[] = {
        "../secret.txt", "..", "a/../../secret.txt", "./g.txt", "/etc/passwd", "a//b", "a/",
        "C:/secret.txt", "C:secret.txt", "..\\secret.txt", "\\\\server\\share\\x", "a\\b",
        "g.txt:stream", "nul", "NUL.txt", "a/Com1.txt", "lpt9", ".git", "g.txt.", "g txt",
        "%APPDATA%", "~/x", "g*.txt", "\xC3\xB6.txt" };
    FILE *f = host_fopen("secret.txt", "wb");
    if (f) { fputs(TOPIC, f); fclose(f); }
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        char m[300];
        snprintf(m, sizeof m, HEAD "capabilities = guide\nguide = %s\n", paths[i]);
        refused(m, "g.txt", TOPIC, PACK_BAD, "line 6: This must be the name of a file");
    }
    /* No settings but those of the picture, and no keys of the game or the system. */
    refused(PICTURE, "p.ini", "game_dir = x\n", PACK_BAD, "'game_dir' is not known");
    refused(PICTURE, "p.ini", "fullscreen = on\n", PACK_BAD, "'fullscreen' is not known");
    refused(KEYS, "k.ini", "profile = default\npause = F10\n", PACK_BAD, "Use 1 to 24");
    refused(KEYS, "k.ini", "profile = [x]\npause = F10\n", PACK_BAD, "Use 1 to 24");
    refused(KEYS, "k.ini", "profile = K\npause = A\n", PACK_BAD, "The game reads");
    refused(KEYS, "k.ini", "profile = K\npause = Alt+F4\n", PACK_BAD, "operating system");
    refused(KEYS, "k.ini", "profile = K\npause = Ctrl+Shift+F9\n", PACK_BAD, "always opens");
    /* Text: broken or overlong UTF-8, control characters, reversed text, a format. */
    static const char *const texts[] = { "\xFF", "\xC3", "\xC0\xAF", "\xED\xA0\x80",
        "\xF4\x90\x80\x80", "\x1B[2J", "\x7F", "\xC2\x9B", "\xE2\x80\xAE" };
    for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
        char t[100];
        snprintf(t, sizeof t, "[a]\ntitle = T\ntext = %s", texts[i]);
        refused(GUIDE, "g.txt", t, PACK_BAD, "not UTF-8 text");
    }
    clean();
    put("p", "pack.ini", GUIDE);
    put_n("p", "g.txt", TOPIC "\0evil", sizeof TOPIC "\0evil" - 1);
    packs_scan();
    CHECK(strstr(packs_get(0)->why, "not UTF-8 text") != NULL);
    refused("format = 1\n%s%n%s = %n\n", NULL, NULL, PACK_BAD, "'%s%n%s' is not known");

    /* Sizes and counts. */
    static char big[PACK_FILE_MAX + 2];
    memset(big, '#', sizeof big - 1);
    refused(GUIDE, "g.txt", big, PACK_BAD, "Larger than 64 KB");
    refused(big, NULL, NULL, PACK_BAD, "pack.ini: Larger than 64 KB");
    big[PACK_FILE_MAX] = '\0';
    refused(GUIDE, "g.txt", big, PACK_BAD, "This is empty");
    char many[4000] = "";
    for (int i = 0; i <= PACK_TOPICS_MAX; i++)
        sprintf(many + strlen(many), "[t%d]\ntitle = T\ntext = x\n", i);
    refused(GUIDE, "g.txt", many, PACK_BAD, "More than 16 topics");
    strcpy(many, "[a]\ntitle = T\n");
    for (int i = 0; i < 13; i++) {
        strcat(many, "text = ");
        for (int k = 0; k < 10; k++) strcat(many, "0123456789");
        strcat(many, "\n");
    }
    refused(GUIDE, "g.txt", many, PACK_BAD, "line 14: Longer than 1200");
    strcpy(many, "profile = K\n");
    for (int i = 0; i <= HOST_ACTIONS_MAX; i++) strcat(many, "pause = F10\n");
    refused(KEYS, "k.ini", many, PACK_BAD, "Too many shortcuts");
    /* A text full of names of functions is cut, not overrun. */
    strcpy(many, "[a]\ntitle = T\n");
    for (int i = 0; i < 10; i++)
        strcat(many, "text = {a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{a}{\n");
    const Pack *p = one(GUIDE, "g.txt", many);
    char list[1024], body[HOST_REFERENCE_BODY_MAX];
    CHECKF(p->state == PACK_OK, "%.200s", p->why);
    packs_enabled_with(0, 1, list, sizeof list);
    packs_set_enabled(list);
    host_reference_body(host_reference_count() - 1, body, sizeof body);
    CHECK(strlen(body) == sizeof body - 1);
    packs_set_enabled("");

    /* A folder where the file should be. */
    clean();
    put("p", "pack.ini", GUIDE);
    host_mkdir(DIR_ "/p/g.txt");
    packs_scan();
    CHECKF(strstr(packs_get(0)->why, "g.txt: This is not a file"), "%.200s", packs_get(0)->why);
}

/* A link to a folder: a junction on Windows, which needs no rights. */
static int link_folder(const char *at, const char *to)
{
    char a[HOST_PATH_MAX], b[HOST_PATH_MAX];
    host_path_abs(at, a, sizeof a);
    host_path_abs(to, b, sizeof b);
#ifdef _WIN32
    static char cmd[2 * HOST_PATH_MAX + 40];
    snprintf(cmd, sizeof cmd, "mklink /J \"%s\" \"%s\" >nul 2>&1", a, b);
    return system(cmd) == 0;
#else
    return symlink(b, a) == 0;
#endif
}

static void test_links(void)
{
    host_mkdir("outside");
    FILE *f = host_fopen("outside/g.txt", "wb");
    if (f) { fputs(TOPIC, f); fclose(f); }
    clean();
    put("p", "pack.ini", HEAD "capabilities = guide\nguide = sub/g.txt\n");
    CHECK(link_folder(DIR_ "/p/sub", "outside"));
    packs_scan();
    CHECKF(strstr(packs_get(0)->why, "leads out of the pack"), "%.200s", packs_get(0)->why);
    /* Next to the pack, with a name that starts the same. */
    clean();
    put("p", "pack.ini", HEAD "capabilities = guide\nguide = sub/g.txt\n");
    put("p2", "g.txt", TOPIC);
    CHECK(link_folder(DIR_ "/p/sub", DIR_ "/p2"));
    packs_scan();
    CHECKF(strstr(packs_get(0)->why, "leads out of the pack"), "%.200s", packs_get(0)->why);
    /* Inside the pack is fine. */
    clean();
    put("p", "pack.ini", HEAD "capabilities = guide\nguide = sub/g.txt\n");
    host_mkdir(DIR_ "/p/real");
    put("p", "real/g.txt", TOPIC);
    CHECK(link_folder(DIR_ "/p/sub", DIR_ "/p/real"));
    packs_scan();
    CHECKF(packs_get(0)->state == PACK_OK, "%.200s", packs_get(0)->why);
    /* The whole pack. */
    clean();
    CHECK(link_folder(DIR_ "/q", "outside"));
    packs_scan();
    CHECKF(packs_count() == 1 && strstr(packs_get(0)->why, "link to another folder"),
           "%d %.200s", packs_count(), packs_count() ? packs_get(0)->why : "");
#ifndef _WIN32
    clean();
    put("p", "pack.ini", GUIDE);
    CHECK(symlink("/dev/zero", DIR_ "/p/g.txt") == 0);
    packs_scan();
    CHECKF(strstr(packs_get(0)->why, "leads out"), "%.200s", packs_get(0)->why);
#endif
    clean();
    CHECK(host_path_kind("outside/g.txt") == HOST_PATH_FILE);
}

static void test_folders(void)
{
    char id[80], list[1024];
    clean();
    put("bad name", "pack.ini", GUIDE);
    put("0123456789012345678901234567890123", "pack.ini", GUIDE);
    put("gr\xC3\xBCn", "pack.ini", GUIDE);
    packs_scan();
    CHECK(packs_count() == 3);
    for (int i = 0; i < 3; i++)
        CHECKF(strstr(packs_get(i)->why, "Rename this folder"), "%.200s", packs_get(i)->why);
    CHECK(!strcmp(packs_get(2)->id, "gr??n"));
    /* The first ones by name, whatever order the folder gives. */
    clean();
    for (int i = PACKS_MAX + 4; i >= 0; i--) {
        snprintf(id, sizeof id, "pack-with-a-long-name-0123456-%02d", i);
        put(id, "pack.ini", GUIDE);
        put(id, "g.txt", TOPIC);
    }
    packs_scan();
    CHECK(packs_count() == PACKS_MAX && packs_left_out());
    /* All of them on fit into the setting. */
    int own = host_reference_count();
    packs_set_enabled("");
    for (int i = 0; i < PACKS_MAX; i++) {
        snprintf(id, sizeof id, "pack-with-a-long-name-0123456-%02d", i);
        CHECK(!strcmp(packs_get(i)->id, id) && packs_get(i)->state == PACK_OK);
        packs_enabled_with(i, 1, list, sizeof list);
        packs_set_enabled(list);
    }
    CHECK(packs_get(0)->on && packs_get(PACKS_MAX - 1)->on);
    CHECK(host_reference_count() == own + PACKS_MAX);
    packs_enabled_with(3, 0, list, sizeof list);
    packs_set_enabled(list);
    CHECK(packs_get(2)->on && !packs_get(3)->on && packs_get(4)->on);
    /* Junk in the setting does nothing. */
    packs_set_enabled(",,: :::, pack-with-a-long-name-0123456-01, x:y,");
    CHECK(host_reference_count() == own && !packs_get(1)->on);
    packs_set_enabled("");
}

static const char *prefs(void)
{
    static char buf[4096];
    FILE *f = fopen(PREFS, "rb");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return buf;
}

static int key(HostUiKey k) { return host_ui_key_event(&g_ui, k); }
static void draw(int w, int h)
{
    static uint8_t rgb[1280 * 720 * 3];
    CHECK(host_ui_render_rgb(&g_ui, rgb, w, h) == 1);
}
static void looks(void) { layout_check(host_ui_pages(&g_ui), "extension packs"); }
static void click(int area)
{
    HwRect r;
    CHECK(packs_page_button_rect(area, &r));
    host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + r.h / 2, 0, 1);
    host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
    looks();
}

static void test_page(void)
{
    static const int sizes[][2] = { {200, 110}, {320, 200}, {640, 350}, {640, 480},
                                    {1280, 720} };
    HostUiHost host;
    HwRect r;
    int own = host_reference_count();
    remove(PREFS);
    FILE *f = fopen(PREFS, "wb");
    if (f) { fputs("volume = 70\n", f); fclose(f); }
    memset(&host, 0, sizeof host);
    host.prefs_path = PREFS;
    host_ui_init(&g_ui, &host);
    host_ui_set_client_size(&g_ui, 640, 350);
    CHECK(packs_page_register(&g_ui) == 0);

    clean();
    host_pages_open(host_ui_pages(&g_ui), HOST_PAGE_PACKS);
    draw(640, 350);
    looks();
    SPEAKS(host_ui_pages(&g_ui), HOST_PAGE_PACKS, "Extension packs|There are no extension packs|and open this page again");
    CHECK(strstr(packs_page_detail(), "There are no extension packs") &&
          strstr(packs_page_detail(), packs_folder()));
    key(HOST_UI_KEY_ENTER); key(HOST_UI_KEY_DOWN); key(HOST_UI_KEY_TAB);
    CHECK(packs_page_area() == PACKS_CLOSE);
    key(HOST_UI_KEY_ENTER);
    CHECK(!host_ui_is_open(&g_ui) && strcmp(prefs(), "volume = 70\n") == 0);

    copy_sample("evening");
    put("broken", "pack.ini", "format = 7\n");
    host_pages_open(host_ui_pages(&g_ui), HOST_PAGE_PACKS);
    CHECK(packs_page_selected() == 0 && strstr(packs_page_detail(), "newer Lovelock (7)"));
    looks();
    SPEAKS(host_ui_pages(&g_ui), HOST_PAGE_PACKS, "Extension packs|broken, Too new|needs a newer Lovelock (7)|Enter on or off");
    key(HOST_UI_KEY_ENTER);             /* cannot be turned on */
    click(PACKS_SWITCH);
    CHECK(!strstr(prefs(), "extensions") && !packs_page_message()[0]);
    CHECK(packs_page_row_rect(1, &r));
    host_ui_mouse_button(&g_ui, r.x + 5, r.y + 5, 0, 1);
    CHECK(packs_page_selected() == 1);
    CHECK(strstr(packs_page_detail(), "- Quick-save to slot 1: Ctrl+1, Ctrl+F11") &&
          strstr(packs_page_detail(), "- Filter: crt") &&
          strstr(packs_page_detail(), "- A quiet evening"));
    click(PACKS_PICTURE);               /* still off: does nothing */
    click(PACKS_SHORTCUTS);
    CHECK(!strcmp(prefs(), "volume = 70\n") && host_profile_count() == 1);

    key(HOST_UI_KEY_ENTER);
    CHECK(packs_get(1)->on && host_reference_count() == own + 1);
    CHECKF(strstr(prefs(), "extensions = evening:") && strstr(prefs(), "volume = 70\n") &&
           !strstr(prefs(), "display_"), "prefs: %s", prefs());
    CHECK(strstr(packs_page_message(), "The pack is on") != NULL);
    click(PACKS_PICTURE);
    CHECKF(strstr(prefs(), "display_filter = crt") && strstr(prefs(), "display_aspect = 4:3")
           && !strstr(prefs(), "display_scaling"), "prefs: %s", prefs());
    CHECK(g_ui.s[HOST_UI_SET_DISPLAY_FILTER].i == 2);
    click(PACKS_SHORTCUTS);
    CHECK(host_profile_active() == 1 && strstr(packs_page_message(), "'Evening' is in use"));
    click(PACKS_SHORTCUTS);
    CHECK(strstr(packs_page_message(), "already had") != NULL);

    /* A setting fixed on the command line is left alone, and that is said. */
    host_ui_set_initial(&g_ui, HOST_UI_SET_DISPLAY_FILTER, "nearest", HOST_UI_SRC_CLI);
    click(PACKS_PICTURE);
    CHECK(g_ui.s[HOST_UI_SET_DISPLAY_FILTER].i == 0);
    CHECKF(strstr(packs_page_message(), "fixed by CLI"), "%s", packs_page_message());

    /* Long text scrolls with the keyboard; every size draws. */
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        draw(sizes[i][0], sizes[i][1]);
        for (int a = PACKS_SWITCH; a < PACKS_AREAS && i; a++)
            CHECKF(packs_page_button_rect(a, &r) && r.x >= 0 && r.x + r.w <= sizes[i][0],
                   "button %d at %dx%d", a, sizes[i][0], sizes[i][1]);
    }
    host_ui_set_client_size(&g_ui, 640, 350);
    for (int i = 0; i < PACKS_AREAS && packs_page_area() != PACKS_DETAIL; i++)
        key(HOST_UI_KEY_TAB);
    CHECK(packs_page_area() == PACKS_DETAIL);
    looks();
    SPEAKS(host_ui_pages(&g_ui), HOST_PAGE_PACKS, "Extension packs|Details|Version 1.0 by Lovelock|A quiet evening|Shortcuts");
    key(HOST_UI_KEY_END);
    CHECK(packs_page_selected() == 1);

    /* Off: the topics go, what the player took stays. */
    click(PACKS_SWITCH);
    CHECK(!packs_get(1)->on && host_reference_count() == own && host_profile_active() == 1);
    CHECK(strstr(prefs(), "extensions = none") && strstr(prefs(), "display_filter = crt"));
    key(HOST_UI_KEY_ESCAPE);
    CHECK(!host_ui_is_open(&g_ui));

    /* It cannot be saved: say so, and stay off. */
    g_ui.host.prefs_path = "";
    host_pages_open(host_ui_pages(&g_ui), HOST_PAGE_PACKS);
    key(HOST_UI_KEY_DOWN);
    key(HOST_UI_KEY_ENTER);
    CHECK(!packs_get(1)->on && strstr(packs_page_message(), "no host prefs file"));
    key(HOST_UI_KEY_ESCAPE);
}

int main(void)
{
    char err[200];
    host_actions_init(NULL);
    for (size_t i = 0; i < sizeof g_defs / sizeof g_defs[0]; i++)
        CHECKF(host_action_register(&g_defs[i], err, sizeof err) >= 0, "%s", err);
    test_none();
    test_sample();
    test_damaged();
    test_incompatible();
    test_hostile();
    test_links();
    test_folders();
    test_page();
    clean();
    packs_init("", NULL);
    return ht_finish("extension_packs_test");
}
