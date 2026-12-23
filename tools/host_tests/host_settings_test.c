/*
 * host_settings_test.c - the settings table: every row is complete, and
 * parsing, precedence, export/restore and the prefs file follow from it.
 *
 * tools/settings_golden_test.py compares the same behavior of the finished
 * program with a recorded baseline.
 *
 * host-test-sources: src/recomp/host/host_settings.c
 * host-test-sources: src/recomp/host/host_widgets.c
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700       /* symlink, lstat */
#endif
#include "host_test.h"
#include "recomp/host/host_settings.h"
#include "recomp/host/host_widgets.h"
#include "settings_stubs.h"
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

static int same(const char *a, const char *b)
{
    return a && b ? strcmp(a, b) == 0 : a == b;
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f) exit(2);
    fputs(text, f);
    fclose(f);
}

static const char *get(const char *path)
{
    static char buf[16384];
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return buf;
}

static void clear_env(void)
{
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if (host_setting(id)->env) host_env_set(host_setting(id)->env, NULL);
}

static void test_table(void)
{
    int per_tab[HOST_TAB_COUNT] = { 0 };
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        int i = -99, text = s->type == HOST_TYPE_LIST || s->type == HOST_TYPE_PATH;
        CHECKF(s->key && s->label && s->help && s->usage && s->prefs_line,
               "setting %d has all its texts", id);
        if (!s->key || !s->help || !s->usage || !s->prefs_line) continue;
        /* Tests look for this in the program to tell the builds apart.  A Win32
         * build that has it would open real windows in them. */
        CHECKF(!strstr(s->usage, "SDL2") && !strstr(s->help, "SDL2") &&
               !strstr(s->prefs_line, "SDL2"), "%s: names SDL2", s->key);
        CHECKF(host_setting_find(s->key) == id, "%s: key is unique", s->key);
        CHECKF(s->def && host_setting_parse(s, s->def, &i) == 0 &&
               (text || i != -99), "%s: default parses", s->key);
        int hidden = (s->flags & HOST_SET_HIDDEN) != 0;
        CHECKF(hidden == (id == HOST_UI_SET_WINDOW_STATE || id == HOST_UI_SET_DEVICE_VOLUMES ||
                          id == HOST_UI_SET_GUIDE_SEEN || id == HOST_UI_SET_EXTENSIONS),
               "%s: hidden", s->key);
        CHECKF(!s->safe || host_setting_parse(s, s->safe, &i) == 0,
               "%s: safe value parses", s->key);
        CHECKF(hidden ? !s->cli_value && !s->cli_on && !s->cli_off && !s->env :
               s->cli_value || (s->cli_on && s->cli_off), "%s: has options", s->key);
        CHECKF(!s->cli_value || s->cli_needs, "%s: names its argument", s->key);
        CHECKF(!s->cli_value || strstr(s->usage, s->cli_value), "%s in --help",
               s->key);
        CHECKF(!s->cli_off || strstr(s->usage, s->cli_off), "%s off in --help",
               s->key);
        CHECKF(hidden ? !*s->prefs_line && !*s->usage :
               !strncmp(s->prefs_line, "# ", 2) && strstr(s->prefs_line, s->key),
               "%s: commented prefs line", s->key);
        CHECKF(hidden || (s->prefs_line[strlen(s->prefs_line) - 1] == '\n' &&
               s->usage[strlen(s->usage) - 1] == '\n'), "%s: lines end", s->key);
        CHECKF((s->type == HOST_TYPE_ENUM) == (host_choice_count(s) >= 2),
               "%s: choices", s->key);
        CHECKF(s->type != HOST_TYPE_INT || (s->min < s->max && s->step > 0),
               "%s: range", s->key);
        CHECKF(!text || s->empty_text, "%s: text for empty", s->key);
        CHECKF(!(s->flags & HOST_SET_EXPORT) || s->env, "%s: exports to env", s->key);
        CHECKF(s->restart_required || s->apply || (s->flags & HOST_SET_EXPORT),
               "%s: a live setting takes effect", s->key);
        CHECKF(!s->restart_required || !s->apply, "%s: apply is reachable", s->key);
        /* The description box holds four lines of 68 (six of 37 when small),
         * of which one (two) say where the value comes from. */
        CHECKF(hw_text_wrap_count(s->help, 68) <= 2, "%s: help fits", s->key);
        CHECKF(hw_text_wrap_count(s->help, 37) <= 4, "%s: help fits small", s->key);
        for (int k = id + 1; k < HOST_UI_SET_COUNT; k++) {
            const HostSetting *o = host_setting(k);
            CHECKF(!s->env || !same(s->env, o->env), "%s: env is unique", s->key);
            CHECKF(!s->cli_value || !same(s->cli_value, o->cli_value),
                   "%s: option is unique", s->key);
        }
        if (!hidden && s->tab >= 0 && s->tab < HOST_TAB_COUNT) per_tab[s->tab]++;
    }
    for (int tab = 0; tab < HOST_TAB_COUNT; tab++) {
        CHECKF(per_tab[tab] > 0, "tab %s is not empty", host_tab_name(tab));
        CHECK(host_tab_label(tab)[0]);
    }
    CHECK(!host_setting(-1) && !host_setting(HOST_UI_SET_COUNT));
    CHECK(host_setting_find("nope") == -1 && host_setting_find("") == -1);
    CHECK(host_setting_find("SAVE-Backups") == HOST_UI_SET_SAVE_BACKUPS);
    CHECK(host_setting_find("sound-mode") == HOST_UI_SET_SOUND);
}

static void test_values(void)
{
    char buf[64];
    const HostSetting *snd = host_setting(HOST_UI_SET_SOUND);
    const HostSetting *vol = host_setting(HOST_UI_SET_VOLUME);
    const HostSetting *enh = host_setting(HOST_UI_SET_ENHANCE);
    int i = 0;
    CHECK(host_setting_parse(snd, "Sound-Blaster", &i) == 0 && i == 3);
    CHECK(same(host_setting_format(snd, i, NULL, buf, sizeof buf), "sb"));
    CHECK(host_setting_parse(snd, "sound", &i) == -1);
    CHECK(host_setting_parse(snd, "soundblaster sound-blaster", &i) == -1);
    CHECK(host_setting_parse(snd, "", &i) == -1);
    CHECK(host_setting_parse(snd, NULL, &i) == -1);
    CHECK(host_setting_parse(vol, "100", &i) == 0 && i == 100);
    CHECK(host_setting_parse(vol, "101", &i) == -1);
    CHECK(host_setting_parse(vol, "5 ", &i) == -1);
    CHECK(same(host_setting_format(enh, 0, "", buf, sizeof buf), "none"));
    CHECK(same(host_setting_format(host_setting(HOST_UI_SET_EXE), 0, NULL, buf,
                                   sizeof buf), ""));
}

/* What the runtime should find in the environment for value i. */
static const char *exported(const HostSetting *s, int i, char *buf, size_t n)
{
    if (s->type != HOST_TYPE_BOOL) return host_setting_format(s, i, NULL, buf, n);
    snprintf(buf, n, "%d", i);
    return buf;
}

/* Every combination of sources for one numeric setting of each kind. */
static void test_precedence(void)
{
    static const struct { int id; const char *cli, *env, *prefs; int c, e, p, d; }
    t[] = {
        { HOST_UI_SET_VOLUME, "--volume=33", "22", "volume = 11", 33, 22, 11, 100 },
        { HOST_UI_SET_MUTE, "--mute", "0", "mute = on", 1, 0, 1, 0 },
        { HOST_UI_SET_GAIN_ADLIB, "--gain-adlib=150", "900", "gain-adlib = 30",
          150, 200, 30, 100 },
        { HOST_UI_SET_BALANCE, "--balance=-40", "-900", "balance = 70",
          -40, -100, 70, 0 },
        { HOST_UI_SET_MONO, "--no-mono", "1", "mono = on", 0, 1, 1, 0 },
        { HOST_UI_SET_LIMITER, "--limiter", "0", "limiter = on", 1, 0, 1, 0 },
        { HOST_UI_SET_SPEAKER_TONE, "--speaker-tone=low-pass", "Softened",
          "speaker-tone = low-pass", 2, 1, 2, 0 },
        { HOST_UI_SET_SPEAKER_CUTOFF, "--speaker-cutoff=3000", "99999",
          "speaker_cutoff = 500", 3000, 8000, 500, 2000 },
        { HOST_UI_SET_SAVE_BACKUPS, "--no-save-backups", "yes", "save-backups = 0",
          0, 1, 0, 1 },
        { HOST_UI_SET_SUBSTITUTE_RESOURCES, "--substitute-resources", "off",
          "substitute_resources = on", 1, 0, 1, 0 },
        { HOST_UI_SET_SOUND, "--sound=n", "tandy", "sound = pc", 7, 6, 4, 0 },
        { HOST_UI_SET_SCREENSHOT_FORMAT, "--screenshot-format=bmp", "PNG",
          "screenshot_format = bmp", 1, 0, 1, 0 },
        { HOST_UI_SET_DISPLAY_FILTER, "--display-filter=crt", "Nearest",
          "display_filter = sharp", 2, 0, 1, 0 },
        { HOST_UI_SET_DISPLAY_ASPECT, "--display-aspect=stretch", "square",
          "display-aspect = 4:3", 2, 0, 1, 0 },
        { HOST_UI_SET_DISPLAY_SCALING, "--display-scaling=integer", "auto",
          "display_scaling: fit", 1, 0, 2, 0 },
        { HOST_UI_SET_PALETTE, "--palette=tritan", "high-contrast",
          "palette: deuteranopia", 3, 4, 2, 0 },
        { HOST_UI_SET_CRT_SCANLINES, "--crt-scanlines=70", "0",
          "crt-scanlines = 5", 70, 0, 5, 40 },
        { HOST_UI_SET_GAMMA, "--gamma=-50", "100", "gamma = 20", -50, 100, 20, 0 },
        { HOST_UI_SET_REDUCE_MOTION, "--reduce-motion=off", "on",
          "reduce_motion: off", 2, 1, 2, 0 },
        { HOST_UI_SET_MOUSE_WHEEL, "--no-mouse-wheel", "yes", "mouse-wheel = off",
          0, 1, 0, 1 },
        { HOST_UI_SET_SCALE, "--scale=3", NULL, "scale = 1", 3, 0, 1, 0 },
        { HOST_UI_SET_FULLSCREEN, "--windowed", NULL, "fullscreen = on", 0, 0, 1, 0 },
    };
    for (size_t k = 0; k < sizeof t / sizeof t[0]; k++) {
        const HostSetting *s = host_setting(t[k].id);
        for (int mask = 0; mask < 8; mask++) {
            int has_cli = mask & 1, has_env = (mask & 2) && t[k].env;
            int has_prefs = mask & 4;
            static HostSettings hs;
            memset(&hs, 0, sizeof hs);
            clear_env();
            put("p.ini", has_prefs ? t[k].prefs : "# nothing\n");
            CHECK(host_settings_load_prefs(&hs, "p.ini") == 0);
            char arg[64];
            char *argv[2] = { (char *)"x", arg };
            int at = 1;
            snprintf(arg, sizeof arg, "%s", t[k].cli);
            if (has_cli) CHECK(host_settings_parse_arg(&hs, 2, argv, &at) == 1);
            if (has_env) host_env_set(s->env, t[k].env);
            CHECK(host_settings_resolve(&hs) == 0);
            const HostSettingValue *v = &hs.value[t[k].id];
            int want = has_cli ? t[k].c : has_env ? t[k].e :
                       has_prefs ? t[k].p : t[k].d;
            CHECKF(v->i == want, "%s mask %d is %d, want %d", s->key, mask, v->i,
                   want);
            CHECKF(v->source == (has_cli ? HOST_UI_SRC_CLI : has_env ?
                   HOST_UI_SRC_ENV : has_prefs ? HOST_UI_SRC_PREFS :
                   HOST_UI_SRC_DEFAULT), "%s mask %d source", s->key, mask);

            /* The runtime sees command line and prefs values; the user's own
             * variable is left as it is. */
            CHECK(host_settings_export_env(&hs) == 0);
            if (!s->env) continue;
            const char *now = getenv(s->env);
            if (!(s->flags & HOST_SET_EXPORT) || !(has_cli || has_prefs || has_env) ||
                (has_env && !has_cli)) {
                CHECKF(same(now, has_env ? t[k].env : NULL), "%s mask %d env kept",
                       s->key, mask);
            } else {
                char text[16];
                CHECKF(same(now, exported(s, want, text, sizeof text)),
                       "%s mask %d exported", s->key, mask);
            }
        }
    }
    clear_env();
}

static void test_text_sources(void)
{
    static HostSettings hs;
    const char *env_enh = host_setting(HOST_UI_SET_ENHANCE)->env;
    char *argv[4] = { (char *)"x", (char *)"--no-enhance", (char *)"--exe",
                      (char *)"a b.exe" };
    int at = 1;
    memset(&hs, 0, sizeof hs);
    put("p.ini", "enhance = guest-trace\nkeymap = k.map\ngame-dir = 'my dir'\n");
    CHECK(host_settings_load_prefs(&hs, "p.ini") == 0);
    CHECK(host_settings_resolve(&hs) == 0);
    CHECK(same(hs.value[HOST_UI_SET_ENHANCE].text, "guest-trace"));
    CHECK(same(hs.value[HOST_UI_SET_KEYMAP].text, "k.map"));
    CHECK(same(hs.value[HOST_UI_SET_GAME_DIR].text, "my dir"));
    CHECK(same(hs.value[HOST_UI_SET_EXE].text, ""));
    CHECK(host_settings_parse_arg(&hs, 4, argv, &at) == 1 && at == 1);
    at = 2;
    CHECK(host_settings_parse_arg(&hs, 4, argv, &at) == 1 && at == 3);
    CHECK(host_settings_resolve(&hs) == 0);
    CHECK(same(hs.value[HOST_UI_SET_ENHANCE].text, "") &&
          hs.value[HOST_UI_SET_ENHANCE].source == HOST_UI_SRC_CLI);
    CHECK(same(hs.value[HOST_UI_SET_EXE].text, "a b.exe"));
    (void)env_enh;

    CHECK(host_settings_arg_takes_value("--volume"));
    CHECK(!host_settings_arg_takes_value("--volume=3"));
    CHECK(!host_settings_arg_takes_value("--mute"));
    argv[1] = (char *)"--elsewhere";
    at = 1;
    CHECK(host_settings_parse_arg(&hs, 4, argv, &at) == 0 && at == 1);
}

/* Restart game must hand the child the user's own environment. */
static void test_restore_env(void)
{
    static HostSettings hs;
    char err[64], text[16], longest[3000];
    memset(longest, '7', sizeof longest - 1);
    longest[sizeof longest - 1] = '\0';
    clear_env();
    host_env_set("SIMEARTH_MUTE", "0");
    host_env_set("SIMEARTH_VOLUME", longest);
    host_env_set("SIMEARTH_SOUND", "pc");
    host_settings_save_env();
    memset(&hs, 0, sizeof hs);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        HostSettingValue v = { 1, "x", HOST_UI_SRC_PREFS };
        CHECK(host_setting_apply(s, &v, err, sizeof err) == 0);
        if (s->flags & HOST_SET_EXPORT)
            CHECKF(same(getenv(s->env), exported(s, 1, text, sizeof text)),
                   "%s: apply exports", s->key);
    }
    CHECK(host_apply_volume_call.count == 1 && host_apply_volume_call.i == 1);
    host_settings_restore_env();
    CHECK(same(getenv("SIMEARTH_MUTE"), "0"));
    CHECK(same(getenv("SIMEARTH_VOLUME"), longest));
    CHECK(same(getenv("SIMEARTH_SOUND"), "pc"));
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        if ((s->flags & HOST_SET_EXPORT) && id != HOST_UI_SET_MUTE &&
            id != HOST_UI_SET_VOLUME)
            CHECKF(getenv(s->env) == NULL, "%s: unset again", s->key);
    }
    /* A failed apply exports nothing. */
    host_apply_volume_call.fail = 1;
    HostSettingValue v = { 5, NULL, HOST_UI_SRC_PREFS };
    CHECK(host_setting_apply(host_setting(HOST_UI_SET_VOLUME), &v, err,
                             sizeof err) == -1);
    CHECK(same(getenv("SIMEARTH_VOLUME"), longest));
    settings_stubs_reset();
    clear_env();
}

static void test_prefs_writer(void)
{
    char err[256];
    /* A later alternative spelling would otherwise still win. */
    put("w.ini", "\xEF\xBB\xBFvolume = 5\r\n# note\r\nsave_backups = on\r\n"
                 "colour = red\ncolour = blue\n\nSave-Backups = off\nvolume = 6");
    CHECK(host_prefs_update_file("w.ini", "save_backups", "true", err, sizeof err) == 0);
    CHECK(same(get("w.ini"), "\xEF\xBB\xBFvolume = 5\r\n# note\r\nsave_backups = true\n"
                             "colour = red\ncolour = blue\n\nvolume = 6"));
    CHECK(host_prefs_remove_key("w.ini", "volume", err, sizeof err) == 0);
    CHECK(same(get("w.ini"), "\xEF\xBB\xBF# note\r\nsave_backups = true\n"
                             "colour = red\ncolour = blue\n\n"));
    /* A missing file: removing succeeds, updating creates it. */
    remove("w.ini");
    CHECK(host_prefs_remove_key("w.ini", "volume", err, sizeof err) == 0);
    CHECK(host_prefs_update_file("w.ini", "volume", "9", err, sizeof err) == 0);
    CHECK(same(get("w.ini"), "volume = 9\n"));
    remove("w.ini");
}

/* window_state is no setting, and damage to it never stops the game. */
static void test_window_state(void)
{
    static HostSettings hs;
    static char big_volumes[2000];
    char err[256];
    memset(&hs, 0, sizeof hs);
    put("s.ini", "volume = 5\nWindow_State = at=1,2 name=A = B\n");
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0);
    CHECK(host_settings_resolve(&hs) == 0);
    CHECK(same(hs.value[HOST_UI_SET_WINDOW_STATE].text, "at=1,2 name=A = B"));
    CHECK(hs.value[HOST_UI_SET_WINDOW_STATE].source == HOST_UI_SRC_PREFS);
    CHECK(hs.value[HOST_UI_SET_SCALE].source == HOST_UI_SRC_DEFAULT);
    CHECK(hs.value[HOST_UI_SET_FULLSCREEN].source == HOST_UI_SRC_DEFAULT);
    CHECK(host_prefs_update_file("s.ini", "window_state", "at=3,4", err,
                                 sizeof err) == 0);
    CHECK(same(get("s.ini"), "volume = 5\nwindow_state = at=3,4\n"));
    /* Damaged and empty values never stop a start. */
    put("s.ini", "window_state = \x01 what\nwindow_state =\n");
    memset(&hs, 0, sizeof hs);
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0);
    CHECK(same(hs.prefs[HOST_UI_SET_WINDOW_STATE].text, ""));
    snprintf(big_volumes, sizeof big_volumes, "device_volumes = %01500d\nvolume = 5\n", 1);
    put("s.ini", big_volumes);
    memset(&hs, 0, sizeof hs);
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0);
    CHECK(same(hs.prefs[HOST_UI_SET_DEVICE_VOLUMES].text, ""));
    CHECK(hs.prefs[HOST_UI_SET_VOLUME].i == 5);
    /* Neither does one of any length, and saving replaces it.  Other keys keep
     * the error. */
    static const int extra[] = { 1000, 1007, 1008, 1009, 1010, 1023, 1024, 5000 };
    static char big[6000], text[6100];
    for (int i = 0; i < 8; i++)
        for (int end = 0; end < 2; end++) {
            memset(big, 'x', sizeof big);
            big[extra[i]] = '\0';
            snprintf(text, sizeof text, "window_state = %s%s", big,
                     end ? "" : "\nvolume = 5\n");
            put("s.ini", text);
            memset(&hs, 0, sizeof hs);
            CHECKF(host_settings_load_prefs(&hs, "s.ini") == 0, "%d bytes load",
                   extra[i]);
            CHECK(hs.prefs[HOST_UI_SET_WINDOW_STATE].source == HOST_UI_SRC_PREFS);
            CHECK(end || hs.prefs[HOST_UI_SET_VOLUME].i == 5);
            CHECK(host_prefs_update_file("s.ini", "window_state", "at=3,4", err,
                                         sizeof err) == 0);
            CHECK(same(get("s.ini"), end ? "window_state = at=3,4\n" :
                                     "window_state = at=3,4\nvolume = 5\n"));
        }
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    /* Safe mode does not use it, and its repair has nothing to do. */
    snprintf(text, sizeof text, "window_state = %s\nvolume = 5\n", big);
    put("s.ini", text);
    memset(&hs, 0, sizeof hs);
    hs.safe_mode = 1;
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0 && !hs.prefs_problems);
    CHECK(hs.saved[HOST_UI_SET_WINDOW_STATE] && hs.saved[HOST_UI_SET_VOLUME]);
    CHECK(host_prefs_repair("s.ini", err, sizeof err) == 0);
    put("s.ini", "window_state = at=1,2\n");
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0);
    CHECK(host_settings_resolve(&hs) == 0);
    CHECK(same(hs.value[HOST_UI_SET_WINDOW_STATE].text, ""));
    memset(&hs, 0, sizeof hs);
    snprintf(text, sizeof text, "exe = %s\n", big);
    put("s.ini", text);
    CHECK(host_settings_load_prefs(&hs, "s.ini") == -1);
    remove("s.ini");
}

/* The generated file changes nothing, and works with its comments removed. */
static void test_default_prefs(void)
{
    static HostSettings hs;
    static char plain[8192];
    FILE *f = fopen("d.ini", "wb");
    if (!f) exit(2);
    host_settings_write_default_prefs(f);
    fclose(f);
    memset(&hs, 0, sizeof hs);
    CHECK(host_settings_load_prefs(&hs, "d.ini") == 0);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        CHECK(hs.prefs[id].source == HOST_UI_SRC_DEFAULT);
    size_t n = 0;
    for (const char *p = get("d.ini"); *p; ) {
        const char *end = strchr(p, '\n');
        const char *hash = NULL;
        int is_key = 0;
        for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
            size_t k = strlen(host_setting(id)->key);
            if (!strncmp(p, "# ", 2) && !strncmp(p + 2, host_setting(id)->key, k) &&
                !strncmp(p + 2 + k, " = ", 3)) is_key = 1;
        }
        if (is_key) {
            hash = strstr(p + 2, " #");
            size_t len = (size_t)((hash && hash < end ? hash : end) - (p + 2));
            memcpy(plain + n, p + 2, len);
            n += len;
            plain[n++] = '\n';
        }
        p = end + 1;
    }
    plain[n] = '\0';
    put("d.ini", plain);
    CHECK(host_settings_load_prefs(&hs, "d.ini") == 0);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        CHECKF((hs.prefs[id].source == HOST_UI_SRC_PREFS) ==
               !(host_setting(id)->flags & HOST_SET_HIDDEN), "%s in the template",
               host_setting(id)->key);
}

/* --safe-mode: only the game files count, and nothing in the file is fatal. */
static void test_safe_mode(void)
{
    static HostSettings hs;
    static char longest[3000];
    char body[4096], err[256];
    char *argv[2] = { (char *)"x", (char *)"--volume=30" };
    int at = 1;
    memset(longest, 'x', sizeof longest - 1);
    snprintf(body, sizeof body, "\xEF\xBB\xBF" "scale = 9\r\nvolume = 5\ncolour = red\n"
             "%s\nmute = on\nno equals\ngame_dir = games\nexe =\nkeymap = k.map",
             longest);
    put("s.ini", body);
    clear_env();
    settings_stubs_reset();
    memset(&hs, 0, sizeof hs);
    CHECK(host_settings_load_prefs(&hs, "s.ini") == -1);        /* normal start */
    CHECK(hs.prefs_problems == 1);
    memset(&hs, 0, sizeof hs);
    hs.safe_mode = 1;
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0);
    CHECK(hs.prefs_problems == 5);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        CHECKF(hs.saved[id] == (id == HOST_UI_SET_SCALE || id == HOST_UI_SET_VOLUME ||
                                id == HOST_UI_SET_MUTE || id == HOST_UI_SET_GAME_DIR ||
                                id == HOST_UI_SET_EXE || id == HOST_UI_SET_KEYMAP),
               "%s saved", host_setting(id)->key);

    /* Bad variables are ignored, and hidden from the runtime. */
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        if (host_setting(id)->env && id != HOST_UI_SET_GAME_DIR)
            host_env_set(host_setting(id)->env, "7");
    CHECK(host_settings_parse_arg(&hs, 2, argv, &at) == 1);
    CHECK(host_settings_resolve(&hs) == 0 && host_settings_export_env(&hs) == 0);
    for (int id = 0; id < HOST_UI_SET_COUNT; id++) {
        const HostSetting *s = host_setting(id);
        const HostSettingValue *v = &hs.value[id];
        const char *want = s->safe ? s->safe : s->def;
        char got[64], text[64];
        if (id == HOST_UI_SET_VOLUME || (s->flags & HOST_SET_SAFE_KEEP)) continue;
        if (s->type == HOST_TYPE_LIST || s->type == HOST_TYPE_PATH)
            CHECKF(same(v->text, want), "%s is neutral", s->key);
        else
            CHECKF(same(host_setting_format(s, v->i, NULL, got, sizeof got), want),
                   "%s is neutral", s->key);
        CHECKF(v->source == HOST_UI_SRC_DEFAULT, "%s is not locked", s->key);
        CHECKF(!(s->flags & HOST_SET_EXPORT) ||
               same(getenv(s->env), exported(s, v->i, text, sizeof text)),
               "%s: runtime sees the neutral value", s->key);
    }
    CHECK(hs.value[HOST_UI_SET_SCALE].i == 1);
    CHECK(hs.value[HOST_UI_SET_VOLUME].i == 30 && same(getenv("SIMEARTH_VOLUME"), "30"));
    CHECK(same(hs.value[HOST_UI_SET_GAME_DIR].text, "games") &&
          hs.value[HOST_UI_SET_GAME_DIR].source == HOST_UI_SRC_PREFS);
    CHECK(hs.value[HOST_UI_SET_EXE].source == HOST_UI_SRC_DEFAULT);
    host_env_set("SIMEARTH_DIR", "env games");
    CHECK(host_settings_resolve(&hs) == 0);
    CHECK(same(hs.value[HOST_UI_SET_GAME_DIR].text, "env games"));
    clear_env();

    /* Repair: comment out what a normal start rejects and keep the rest. */
    host_validate_keymap_call.fail = 1;
    host_validate_game_dir_call.fail = 1;       /* not ours to judge */
    CHECK(host_prefs_repair("s.ini", err, sizeof err) == 6);
    memset(&hs, 0, sizeof hs);
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0);
    CHECK(hs.prefs[HOST_UI_SET_VOLUME].i == 5 && hs.prefs[HOST_UI_SET_MUTE].i == 1);
    CHECK(same(hs.prefs[HOST_UI_SET_GAME_DIR].text, "games"));
    CHECK(!hs.saved[HOST_UI_SET_SCALE] && !hs.saved[HOST_UI_SET_KEYMAP]);
    CHECK(!strncmp(get("s.ini"), "\xEF\xBB\xBF# disabled by safe mode: scale = 9\n"
                                 "volume = 5\n# disabled by safe mode: colour = red\n", 80));
    CHECK(host_prefs_repair("s.ini", err, sizeof err) == 0);
    settings_stubs_reset();

    /* Nothing to do: a good file keeps its bytes and a missing one stays away. */
    put("s.ini", "volume = 5\r\nmute = on");
    CHECK(host_prefs_repair("s.ini", err, sizeof err) == 0);
    CHECK(same(get("s.ini"), "volume = 5\r\nmute = on"));
    remove("s.ini");
    CHECK(host_prefs_repair("s.ini", err, sizeof err) == 0);
    CHECK(host_prefs_remove_key("s.ini", "volume", err, sizeof err) == 0);
    FILE *f = fopen("s.ini", "rb");
    CHECK(f == NULL);
    if (f) fclose(f);
    CHECK(host_prefs_repair("", err, sizeof err) == 0);

    /* NUL bytes, as in a UTF-16 file. */
    f = fopen("s.ini", "wb");
    if (!f) exit(2);
    fwrite("\xFF\xFEs\0c\0\n\0v\0\n\0", 1, 12, f);
    fclose(f);
    CHECK(host_prefs_repair("s.ini", err, sizeof err) == 1);
    memset(&hs, 0, sizeof hs);
    CHECK(host_settings_load_prefs(&hs, "s.ini") == 0);
    remove("s.ini");
}

/* Is there a file ending in .lvtmp in the current folder? */
static int stray_temp(void)
{
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("*.lvtmp", &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    FindClose(h);
    return 1;
#else
    return system("ls *.lvtmp >/dev/null 2>&1") == 0;
#endif
}

static int hard_link(const char *from, const char *to)
{
#ifdef _WIN32
    return CreateHardLinkA(to, from, NULL) ? 0 : -1;
#else
    return link(from, to);
#endif
}

/* A failed write keeps the old file, and nothing else stays behind. */
static void test_prefs_replace(void)
{
    static const char OLD[] = "# mine\nvolume = 5\nbroken\n";
    static const char *const fault[] = { "write", "publish" };
    char err[256];
    for (int k = 0; k < 2; k++) {
        put("r.ini", OLD);
        host_env_set("SIMEARTH_PREFS_FAULT", fault[k]);
        err[0] = '\0';
        CHECKF(host_prefs_update_file("r.ini", "volume", "7", err, sizeof err) == -1 &&
               strstr(err, "cannot write prefs file 'r.ini'"), "%s: update", fault[k]);
        CHECKF(host_prefs_remove_key("r.ini", "volume", err, sizeof err) == -1,
               "%s: remove", fault[k]);
        CHECKF(host_prefs_repair("r.ini", err, sizeof err) == -1, "%s: repair",
               fault[k]);
        CHECKF(same(get("r.ini"), OLD) && !stray_temp(), "%s: file kept", fault[k]);
        remove("r.ini");
        CHECKF(host_prefs_create_default("r.ini", err, sizeof err) == -1 &&
               same(get("r.ini"), "") && !stray_temp(), "%s: default", fault[k]);
        FILE *f = fopen("r.ini", "rb");
        CHECKF(f == NULL, "%s: no partial file", fault[k]);
        if (f) fclose(f);
    }

    /* No temporary file possible: write in place. */
    put("r.ini", OLD);
    host_env_set("SIMEARTH_PREFS_FAULT", "temp");
    CHECK(host_prefs_update_file("r.ini", "volume", "7", err, sizeof err) == 0);
    CHECK(same(get("r.ini"), "# mine\nvolume = 7\nbroken\n"));
    host_env_set("SIMEARTH_PREFS_FAULT", NULL);

    /* Links stay links. */
    remove("hard.ini");
    if (hard_link("r.ini", "hard.ini") == 0) {
        CHECK(host_prefs_update_file("hard.ini", "volume", "8", err, sizeof err) == 0);
        CHECK(same(get("r.ini"), "# mine\nvolume = 8\nbroken\n"));
        remove("hard.ini");
    }
#ifndef _WIN32
    struct stat st;
    remove("soft.ini");
    CHECK(symlink("r.ini", "soft.ini") == 0 && chmod("r.ini", 0640) == 0);
    CHECK(host_prefs_update_file("soft.ini", "volume", "9", err, sizeof err) == 0);
    CHECK(lstat("soft.ini", &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(same(get("r.ini"), "# mine\nvolume = 9\nbroken\n"));
    CHECK(stat("r.ini", &st) == 0 && (st.st_mode & 0777) == 0640);
    remove("r.ini");
    CHECK(host_prefs_update_file("soft.ini", "volume", "3", err, sizeof err) == 0);
    CHECK(lstat("soft.ini", &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(same(get("r.ini"), "volume = 3\n"));
    remove("soft.ini");
#endif
    CHECK(!stray_temp());
    remove("r.ini");
    CHECK(host_prefs_create_default("r.ini", err, sizeof err) == 0 &&
          strstr(get("r.ini"), "volume"));
    remove("r.ini");
}

static void test_help(void)
{
    FILE *f = fopen("help.txt", "wb");
    if (!f) exit(2);
    host_settings_print_help(f, "1.2.3");
    fclose(f);
    const char *help = get("help.txt");
    CHECK(!strncmp(help, "Lovelock 1.2.3\n\nUsage: ", 23));
    for (int id = 0; id < HOST_UI_SET_COUNT; id++)
        CHECKF(strstr(help, host_setting(id)->usage) != NULL, "%s in --help",
               host_setting(id)->key);
    CHECK(strstr(help, "  --safe-mode ") != NULL);
    CHECK(strstr(help, "  --prefs FILE") && strstr(help, "  F9  ") &&
          strstr(help, "Precedence: "));
    remove("help.txt");
}

int main(void)
{
    test_table();
    test_values();
    test_precedence();
    test_text_sources();
    test_restore_env();
    test_prefs_writer();
    test_window_state();
    test_default_prefs();
    test_safe_mode();
    test_prefs_replace();
    test_help();
    remove("p.ini");
    remove("d.ini");
    return ht_finish("host_settings");
}
