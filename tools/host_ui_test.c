/*
 * host_ui_test.c - game-free headless tests for src/recomp/host_ui.c.
 *
 * Covers: option inventory/classification, CLI/env locking, hot-apply vs
 * restart-required commit, comment-preserving prefs persistence, text edit
 * validation/cancel, keyboard + mouse navigation, headless RGB rendering,
 * clipboard shortcuts, restart confirmation decision, and modal states.  Built/run by
 * tools/host_ui_test.py (MSVC or gcc; no game files, no window).  Widget, page
 * and scaled-rendering tests live in tools/host_tests/.
 *
 * host-test-sources: src/recomp/host/host_palette.c
 * host-test-sources: src/recomp/host/device_volumes.c
 * host-test-sources: src/recomp/host_ui.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/host_settings.c
 */
#include "recomp/host_ui.h"
#include "recomp/host/host_clipboard.h"
#include "settings_stubs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int g_checks;
static int g_failures;

static void check_impl(const char *what, int cond, const char *file, int line)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        printf("FAIL %s:%d: %s\n", file, line, what);
    }
}
#define CHECK(cond) check_impl(#cond, (cond) != 0, __FILE__, __LINE__)

struct TestCtx {
    int opened, closed;
    char log[8192];
    int log_lines;
    char last_log[512];
};

static void ctx_log(void *user, const char *line)
{
    struct TestCtx *c = (struct TestCtx *)user;
    if (!line) return;
    c->log_lines++;
    snprintf(c->last_log, sizeof c->last_log, "%s", line);
    size_t n = strlen(c->log);
    size_t l = strlen(line);
    if (n + l + 2 < sizeof c->log) {
        memcpy(c->log + n, line, l);
        n += l;
        c->log[n++] = '\n';
        c->log[n] = '\0';
    }
}

static void ctx_opened(void *user) { ((struct TestCtx *)user)->opened++; }
static void ctx_closed(void *user) { ((struct TestCtx *)user)->closed++; }

static void ctx_reset(struct TestCtx *c)
{
    memset(c, 0, sizeof *c);
    settings_stubs_reset();
    host_validate_enhance_call.reject = "bad";
}

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fputs(text, f);
    fclose(f);
}

static int read_text(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) { if (cap) buf[0] = '\0'; return -1; }
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return (int)n;
}

static void make_ui(HostUi *ui, struct TestCtx *ctx, const char *prefs_path)
{
    HostUiHost host;
    memset(&host, 0, sizeof host);
    host.user = ctx;
    host.prefs_path = prefs_path;
    host.opened = ctx_opened;
    host.closed = ctx_closed;
    host.log = ctx_log;
    host_ui_init(ui, &host);
}

static uint32_t fnv1a(const uint8_t *data, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

static void test_classification(void)
{
    static const struct { const char *key; int tab, restart; }
    expect[] = {
        { "scale", HOST_TAB_DISPLAY, 0 },
        { "fullscreen", HOST_TAB_DISPLAY, 0 },
        { "remember_window", HOST_TAB_DISPLAY, 0 },
        { "display_filter", HOST_TAB_PICTURE, 0 },
        { "display_aspect", HOST_TAB_DISPLAY, 0 },
        { "display_scaling", HOST_TAB_DISPLAY, 0 },
        { "palette", HOST_TAB_PICTURE, 0 },
        { "crt_scanlines", HOST_TAB_PICTURE, 0 },
        { "crt_mask", HOST_TAB_PICTURE, 0 },
        { "crt_softness", HOST_TAB_PICTURE, 0 },
        { "crt_curvature", HOST_TAB_PICTURE, 0 },
        { "crt_vignette", HOST_TAB_PICTURE, 0 },
        { "brightness", HOST_TAB_PICTURE, 0 },
        { "gamma", HOST_TAB_PICTURE, 0 },
        { "reduce_motion", HOST_TAB_PICTURE, 0 },
        { "device_volumes", HOST_TAB_AUDIO, 0 },    /* hidden */
        { "volume", HOST_TAB_AUDIO, 0 },
        { "mute", HOST_TAB_AUDIO, 0 },
        { "mute_minimized", HOST_TAB_AUDIO, 0 },
        { "speech", HOST_TAB_AUDIO, 0 },
        { "speech_rate", HOST_TAB_AUDIO, 0 },
        { "audio_device", HOST_TAB_AUDIO, 0 },
        { "audio_latency", HOST_TAB_AUDIO, 0 },
        { "save_backups", HOST_TAB_SAVES, 0 },
        { "backup_keep", HOST_TAB_SAVES, 0 },
        { "backup_days", HOST_TAB_SAVES, 0 },
        { "backup_max_mb", HOST_TAB_SAVES, 0 },
        { "autosave", HOST_TAB_SAVES, 0 },
        { "autosave_minutes", HOST_TAB_SAVES, 0 },
        { "autosave_years", HOST_TAB_SAVES, 0 },
        { "autosave_quit", HOST_TAB_SAVES, 0 },
        { "autosave_slots", HOST_TAB_SAVES, 0 },
        { "save_recovery", HOST_TAB_SAVES, 0 },
        { "save_dir", HOST_TAB_SAVES, 1 },
        { "open_files", HOST_TAB_SAVES, 0 },
        { "recent_files", HOST_TAB_SAVES, 0 },
        { "start_with", HOST_TAB_SAVES, 1 },
        { "sound", HOST_TAB_AUDIO, 1 },
        { "gain_speaker", HOST_TAB_AUDIO, 0 },
        { "gain_adlib", HOST_TAB_AUDIO, 0 },
        { "gain_covox", HOST_TAB_AUDIO, 0 },
        { "gain_tandy", HOST_TAB_AUDIO, 0 },
        { "balance", HOST_TAB_AUDIO, 0 },
        { "mono", HOST_TAB_AUDIO, 0 },
        { "limiter", HOST_TAB_AUDIO, 0 },
        { "speaker_tone", HOST_TAB_AUDIO, 0 },
        { "speaker_cutoff", HOST_TAB_AUDIO, 0 },
        { "substitute_resources", HOST_TAB_ADVANCED, 1 },
        { "enhance", HOST_TAB_ENHANCEMENTS, 1 },
        { "map_inspector", HOST_TAB_ENHANCEMENTS, 0 },
        { "pause_while_open", HOST_TAB_ENHANCEMENTS, 0 },
        { "pause_unfocused", HOST_TAB_ENHANCEMENTS, 0 },
        { "pause_minimized", HOST_TAB_ENHANCEMENTS, 0 },
        { "map_undo", HOST_TAB_ENHANCEMENTS, 0 },
        { "event_log", HOST_TAB_ENHANCEMENTS, 0 },
        { "event_toast", HOST_TAB_ENHANCEMENTS, 0 },
        { "checklist", HOST_TAB_ENHANCEMENTS, 0 },
        { "screen_cards", HOST_TAB_ENHANCEMENTS, 0 },
        { "goals", HOST_TAB_ENHANCEMENTS, 0 },
        { "guide_seen", HOST_TAB_ENHANCEMENTS, 0 },
        { "extensions", HOST_TAB_ENHANCEMENTS, 0 },
        { "screenshot_format", HOST_TAB_DISPLAY, 0 },
        { "ui_contrast", HOST_TAB_DISPLAY, 0 },
        { "ui_text_size", HOST_TAB_DISPLAY, 0 },
        { "language", HOST_TAB_DISPLAY, 0 },
        { "game_dir", HOST_TAB_ADVANCED, 1 },
        { "exe", HOST_TAB_ADVANCED, 1 },
        { "mouse_wheel", HOST_TAB_INPUT, 0 },
        { "pointer_speed", HOST_TAB_INPUT, 0 },
        { "pointer_acceleration", HOST_TAB_INPUT, 0 },
        { "pointer_halo", HOST_TAB_INPUT, 0 },
        { "pointer_size", HOST_TAB_INPUT, 0 },
        { "gamepad", HOST_TAB_INPUT, 0 },
        { "gamepad_speed", HOST_TAB_INPUT, 0 },
        { "gamepad_deadzone", HOST_TAB_INPUT, 0 },
        { "sticky_modifiers", HOST_TAB_INPUT, 0 },
        { "toggle_right_click", HOST_TAB_INPUT, 0 },
        { "drag_lock", HOST_TAB_INPUT, 0 },
        { "double_click", HOST_TAB_INPUT, 0 },
        { "key_repeat", HOST_TAB_INPUT, 0 },
        { "key_repeat_delay", HOST_TAB_INPUT, 0 },
        { "keymap", HOST_TAB_INPUT, 1 },
        { "window_state", HOST_TAB_DISPLAY, 0 },    /* hidden */
    };
    CHECK(sizeof expect / sizeof expect[0] == HOST_UI_SET_COUNT);
    for (int i = 0; i < HOST_UI_SET_COUNT; i++) {
        const HostSetting *d = host_setting(i);
        CHECK(strcmp(d->key, expect[i].key) == 0);
        CHECK((int)d->tab == expect[i].tab);
        CHECK(d->restart_required == expect[i].restart);
    }
    CHECK(HOST_UI_ROW_RESET_TAB == HOST_UI_SET_COUNT);
    CHECK(HOST_UI_ROW_COUNT == HOST_UI_ROW_SPEAKER_TONE + 1);
}

static void test_prefs_update_file(void)
{
    const char *path = "prefs_update.ini";
    write_text(path,
        "# header comment\n"
        "scale = auto\n"
        "# keep this comment\n"
        "volume = 50\n"
        "volume = 60\n"
        "  mute = off\n"
        "keymap = C:\\old.map");
    char err[256];
    CHECK(host_prefs_update_file(path, "volume", "35", err, sizeof err) == 0);
    char buf[4096];
    read_text(path, buf, sizeof buf);
    CHECK(strstr(buf, "# header comment") != NULL);
    CHECK(strstr(buf, "# keep this comment") != NULL);
    CHECK(strstr(buf, "scale = auto") != NULL);
    CHECK(strstr(buf, "volume = 35\n") != NULL);
    CHECK(strstr(buf, "volume = 50") == NULL);
    CHECK(strstr(buf, "volume = 60") == NULL);
    CHECK(strstr(buf, "mute = off") != NULL);
    CHECK(strstr(buf, "keymap = C:\\old.map") != NULL);

    /* Case-insensitive key match updates in place; new key appends cleanly
     * after a missing trailing newline. */
    CHECK(host_prefs_update_file(path, "VOLUME", "70", err, sizeof err) == 0);
    read_text(path, buf, sizeof buf);
    CHECK(strstr(buf, "VOLUME = 70\n") != NULL);
    CHECK(strstr(buf, "volume = 35") == NULL);
    CHECK(host_prefs_update_file(path, "enhance", "guest-trace", err, sizeof err) == 0);
    read_text(path, buf, sizeof buf);
    CHECK(strstr(buf, "enhance = guest-trace\n") != NULL);
    CHECK(buf[strlen(buf) - 1] == '\n');

    /* Missing file is created with just the requested key; invalid values
     * with newlines are rejected. */
    const char *fresh = "prefs_fresh.ini";
    remove(fresh);
    CHECK(host_prefs_update_file(fresh, "scale", "fit", err, sizeof err) == 0);
    read_text(fresh, buf, sizeof buf);
    CHECK(strcmp(buf, "scale = fit\n") == 0);
    CHECK(host_prefs_update_file(fresh, "scale", "a\nb", err, sizeof err) != 0);
    CHECK(strstr(err, "invalid") != NULL);
    CHECK(host_prefs_update_file("", "scale", "fit", err, sizeof err) != 0);
    CHECK(strstr(err, "empty") != NULL);
    CHECK(host_prefs_update_file("prefs_fresh.ini", "", "x", err, sizeof err) != 0);
    CHECK(host_prefs_remove_key(fresh, "scale", err, sizeof err) == 0);
    read_text(fresh, buf, sizeof buf);
    CHECK(strcmp(buf, "") == 0);
    remove(path);
    remove(fresh);
}

static void test_init_and_sources(void)
{
    HostUi ui;
    struct TestCtx ctx;
    ctx_reset(&ctx);
    make_ui(&ui, &ctx, "unused.ini");
    char buf[256];
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_SCALE, buf, sizeof buf), "auto") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_FULLSCREEN, buf, sizeof buf), "off") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_VOLUME, buf, sizeof buf), "100") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_MUTE, buf, sizeof buf), "off") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_SAVE_BACKUPS, buf, sizeof buf), "on") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_SOUND, buf, sizeof buf), "auto") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_SUBSTITUTE_RESOURCES, buf, sizeof buf), "off") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_ENHANCE, buf, sizeof buf), "none") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_EXE, buf, sizeof buf), "(auto)") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_KEYMAP, buf, sizeof buf), "(none)") == 0);

    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_SCALE, "fit", HOST_UI_SRC_PREFS) == 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_VOLUME, "42", HOST_UI_SRC_CLI) == 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_SOUND, "none", HOST_UI_SRC_ENV) == 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_ENHANCE, "guest-trace", HOST_UI_SRC_PREFS) == 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_MUTE, "1", HOST_UI_SRC_PREFS) == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_SCALE, buf, sizeof buf), "fit") == 0);
    CHECK(strcmp(host_ui_setting_value_text(&ui, HOST_UI_SET_VOLUME, buf, sizeof buf), "42") == 0);
    CHECK(strcmp(host_ui_setting_persist_text(&ui, HOST_UI_SET_MUTE, buf, sizeof buf), "true") == 0);
    CHECK(host_ui_setting_locked(&ui, HOST_UI_SET_VOLUME) == 1);
    CHECK(host_ui_setting_locked(&ui, HOST_UI_SET_SOUND) == 1);
    CHECK(host_ui_setting_locked(&ui, HOST_UI_SET_SCALE) == 0);
    CHECK(host_ui_setting_locked(&ui, HOST_UI_SET_ENHANCE) == 0);
    CHECK(host_ui_setting_locked(&ui, HOST_UI_SET_MUTE) == 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_SCALE, "9x", HOST_UI_SRC_PREFS) != 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_MUTE, "maybe", HOST_UI_SRC_PREFS) != 0);
    CHECK(strcmp(host_ui_source_name(HOST_UI_SRC_CLI), "cli") == 0);
    CHECK(strcmp(host_ui_source_name(HOST_UI_SRC_ENV), "env") == 0);
    CHECK(strcmp(host_ui_source_name(HOST_UI_SRC_PREFS), "prefs") == 0);
    CHECK(strcmp(host_ui_source_name(HOST_UI_SRC_DEFAULT), "default") == 0);
}

static void test_render_headless(void)
{
    HostUi ui;
    struct TestCtx ctx;
    ctx_reset(&ctx);
    const char *prefs = "render_prefs.ini";
    remove(prefs);
    make_ui(&ui, &ctx, prefs);
    enum { W = 640, H = 350 };
    static uint8_t game[W * H * 3];
    static uint8_t frame[W * H * 3];
    static uint8_t frame2[W * H * 3];
    for (size_t i = 0; i < sizeof game; i++) game[i] = (uint8_t)((i * 7 + 13) & 0xFF);
    memcpy(frame, game, sizeof frame);
    memcpy(frame2, game, sizeof frame2);
    HostUiHeadless hb;
    host_ui_headless_init(&hb, &ui, frame, W, H);
    CHECK(host_ui_headless_frame(&hb, game) == 0);
    CHECK(memcmp(frame, game, sizeof frame) == 0); /* closed = untouched */

    int res = host_ui_headless_key(&hb, HOST_UI_KEY_F9);
    CHECK(res & HOST_UI_EVENT_OPENED);
    CHECK(res & HOST_UI_EVENT_HANDLED);
    CHECK(host_ui_is_open(&ui) == 1);
    CHECK(ctx.opened == 1);
    CHECK(strstr(ctx.log, "[UI] open") != NULL);

    CHECK(host_ui_headless_frame(&hb, game) == 1);
    uint32_t overlay_hash = fnv1a(frame, sizeof frame);
    CHECK(overlay_hash != fnv1a(game, sizeof game));
    /* Same state renders deterministically. */
    host_ui_headless_init(&hb, &ui, frame2, W, H);
    CHECK(host_ui_headless_frame(&hb, game) == 1);
    CHECK(fnv1a(frame2, sizeof frame2) == overlay_hash);
    CHECK(memcmp(frame, frame2, sizeof frame) == 0);

    /* Selecting a different row changes the rendered pixels. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_DOWN) & HOST_UI_EVENT_HANDLED);
    host_ui_headless_init(&hb, &ui, frame2, W, H);
    host_ui_headless_frame(&hb, game);
    CHECK(fnv1a(frame2, sizeof frame2) != overlay_hash);

    /* Close restores untouched pass-through. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_F9) & HOST_UI_EVENT_CLOSED);
    CHECK(host_ui_is_open(&ui) == 0);
    CHECK(ctx.closed == 1);
    CHECK(strstr(ctx.log, "[UI] close") != NULL);
    memcpy(frame, game, sizeof frame);
    CHECK(host_ui_headless_frame(&hb, game) == 0);
    CHECK(memcmp(frame, game, sizeof frame) == 0);

    /* Alternate small framebuffer (320x200) renders without crashing. */
    enum { SW = 320, SH = 200 };
    static uint8_t small[SW * SH * 3];
    for (size_t i = 0; i < sizeof small; i++) small[i] = 0x22;
    uint32_t small_before = fnv1a(small, sizeof small);
    HostUiHeadless sbe;
    host_ui_headless_init(&sbe, &ui, small, SW, SH);
    host_ui_headless_key(&sbe, HOST_UI_KEY_F9);
    CHECK(host_ui_headless_frame(&sbe, NULL) == 1);
    CHECK(fnv1a(small, sizeof small) != small_before);
    host_ui_headless_key(&sbe, HOST_UI_KEY_ESCAPE);
    remove(prefs);
}

static void test_hot_changes_and_persist(void)
{
    HostUi ui;
    struct TestCtx ctx;
    ctx_reset(&ctx);
    const char *prefs = "hot_prefs.ini";
    write_text(prefs,
        "# user prefs\n"
        "scale = auto\n"
        "volume = 50\n"
        "# trailing comment\n"
        "mute = off\n");
    make_ui(&ui, &ctx, prefs);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_VOLUME, "50", HOST_UI_SRC_PREFS) == 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_SAVE_BACKUPS, "1", HOST_UI_SRC_PREFS) == 0);
    enum { W = 640, H = 350 };
    static uint8_t game[W * H * 3], frame[W * H * 3];
    memset(game, 0x10, sizeof game);
    HostUiHeadless hb;
    host_ui_headless_init(&hb, &ui, frame, W, H);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_F9) & HOST_UI_EVENT_OPENED);
    CHECK(host_ui_headless_frame(&hb, game) == 1);

    /* Row 0 scale: Right cycles auto -> 1, hot-applied and persisted. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_RIGHT) & HOST_UI_EVENT_CHANGED);
    CHECK(ui.s[HOST_UI_SET_SCALE].i == 1);
    CHECK(ui.s[HOST_UI_SET_SCALE].source == HOST_UI_SRC_PREFS);
    CHECK(host_apply_scale_call.count == 1);
    CHECK(host_apply_scale_call.i == 1);
    CHECK(ui.s[HOST_UI_SET_SCALE].pending_restart == 0);
    CHECK(host_ui_restart_needed(&ui) == 0);
    char buf[2048];
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "scale = 1\n") != NULL);
    CHECK(strstr(buf, "# user prefs") != NULL);
    CHECK(strstr(buf, "# trailing comment") != NULL);
    CHECK(strstr(buf, "volume = 50\n") != NULL);
    CHECK(strstr(ctx.log, "[UI] set scale=1 source=prefs mode=live") != NULL);

    /* Row 1 fullscreen: Enter toggles to true (hot). */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_DOWN) & HOST_UI_EVENT_HANDLED);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(host_apply_fullscreen_call.count == 1);
    CHECK(host_apply_fullscreen_call.i == 1);

    /* Volume: Left decreases 50 -> 45, clamped range. */
    CHECK(settings_goto(&ui, HOST_UI_SET_VOLUME));
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_LEFT) & HOST_UI_EVENT_CHANGED);
    CHECK(ui.s[HOST_UI_SET_VOLUME].i == 45);
    CHECK(host_apply_volume_call.i == 45);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_HOME) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.selected == HOST_UI_SET_VOLUME);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_END) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.selected == HOST_UI_ROW_CLOSE);

    /* Mute: mouse click center toggles to on.  Back to the top first, because the
     * Audio tab scrolls at this size. */
    HostUiRect r;
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_HOME) & HOST_UI_EVENT_HANDLED);
    CHECK(host_ui_row_rect(&ui, HOST_UI_SET_MUTE, &r) == 1);
    CHECK(host_ui_headless_mouse(&hb, r.x + r.w / 2, r.y + r.h / 2, 0, 1) &
          HOST_UI_EVENT_CHANGED);
    CHECK(ui.s[HOST_UI_SET_MUTE].i == 1);
    CHECK(host_apply_mute_call.count == 1);
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "fullscreen = true\n") != NULL);
    CHECK(strstr(buf, "volume = 45\n") != NULL);
    CHECK(strstr(buf, "mute = true\n") != NULL);

    /* Save backups: toggle off hot. */
    CHECK(ui.selected == HOST_UI_SET_MUTE);
    CHECK(settings_goto(&ui, HOST_UI_SET_SAVE_BACKUPS));
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_SPACE) & HOST_UI_EVENT_CHANGED);
    CHECK(ui.s[HOST_UI_SET_SAVE_BACKUPS].i == 0);
    CHECK(strstr(ctx.log, "[UI] apply id=save_backups value=0") != NULL);
    CHECK(strcmp(getenv("SIMEARTH_SAVE_BACKUPS"), "0") == 0);

    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ESCAPE) & HOST_UI_EVENT_CLOSED);
    remove(prefs);
}

static void test_restart_required_and_text_edit(void)
{
    HostUi ui;
    struct TestCtx ctx;
    ctx_reset(&ctx);
    const char *prefs = "restart_prefs.ini";
    write_text(prefs, "# start\nsound = auto\n");
    make_ui(&ui, &ctx, prefs);
    enum { W = 640, H = 350 };
    static uint8_t frame[W * H * 3];
    HostUiHeadless hb;
    host_ui_headless_init(&hb, &ui, frame, W, H);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_F9) & HOST_UI_EVENT_OPENED);

    /* Sound: Right auto -> config; persisted, NOT applied, pending. */
    CHECK(settings_goto(&ui, HOST_UI_SET_SOUND));
    CHECK(ui.selected == HOST_UI_SET_SOUND);
    int res = host_ui_headless_key(&hb, HOST_UI_KEY_RIGHT);
    CHECK(res & HOST_UI_EVENT_CHANGED);
    CHECK(strstr(ctx.log, "apply id=sound") == NULL);
    CHECK(ui.s[HOST_UI_SET_SOUND].pending_restart == 1);
    CHECK(host_ui_restart_needed(&ui) == 1);
    char buf[2048];
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "sound = config\n") != NULL);
    CHECK(strstr(ctx.log, "[UI] set sound=config source=prefs mode=restart-required") != NULL);
    CHECK(strstr(ctx.log, "[UI] pending_restart id=sound value=config") != NULL);
    CHECK(strstr(ui.status, "restart required") != NULL);

    /* Substitute resources: false -> true, restart required. */
    CHECK(settings_goto(&ui, HOST_UI_SET_SUBSTITUTE_RESOURCES));
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(strstr(ctx.log, "apply id=substitute_resources") == NULL);
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "substitute_resources = true\n") != NULL);

    /* Enhance: Enter opens edit; type, backspace, save via Enter. */
    CHECK(settings_goto(&ui, HOST_UI_SET_ENHANCE));
    CHECK(ui.selected == HOST_UI_SET_ENHANCE);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 1); /* HOST_UI_MODE_EDIT */
    CHECK(strstr(ctx.log, "[UI] edit id=enhance") != NULL);
    const char *text = "guest-tracex";
    for (const char *p = text; *p; p++)
        host_ui_headless_char(&hb, (uint32_t)(unsigned char)*p);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_BACKSPACE) & HOST_UI_EVENT_HANDLED);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(ui.mode == 0);
    CHECK(strcmp(ui.s[HOST_UI_SET_ENHANCE].text, "guest-trace") == 0);
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "enhance = guest-trace\n") != NULL);
    CHECK(strstr(ctx.log, "apply id=enhance") == NULL);

    /* Invalid text (validation callback) stays in edit mode and does not
     * change prefs. */
    CHECK(settings_goto(&ui, HOST_UI_SET_ENHANCE));
    /* First clear existing guest-trace edit buffer via Delete/backspaces. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 1);
    while (ui.edit_len > 0)
        host_ui_headless_key(&hb, HOST_UI_KEY_BACKSPACE);
    const char *bad = "bad-spec";
    for (const char *p = bad; *p; p++)
        host_ui_headless_char(&hb, (uint32_t)(unsigned char)*p);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 1); /* still editing */
    CHECK(strstr(ui.status, "rejected by test") != NULL);
    CHECK(strstr(ctx.log, "[UI] error id=enhance") != NULL);
    /* Esc cancels edit and preserves the previously saved value. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ESCAPE) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 0);
    CHECK(strcmp(ui.s[HOST_UI_SET_ENHANCE].text, "guest-trace") == 0);
    CHECK(strstr(ctx.log, "[UI] edit_cancel id=enhance") != NULL);

    /* Text edit with mouse OK/Cancel buttons: keymap. */
    CHECK(settings_goto(&ui, HOST_UI_SET_KEYMAP));
    CHECK(ui.selected == HOST_UI_SET_KEYMAP);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 1);
    const char *kp = "keys.map";
    for (const char *p = kp; *p; p++)
        host_ui_headless_char(&hb, (uint32_t)(unsigned char)*p);
    HostUiRect ok;
    CHECK(host_ui_edit_button_rect(&ui, HOST_UI_EDIT_OK, &ok) == 1);
    CHECK(host_ui_headless_mouse(&hb, ok.x + ok.w / 2, ok.y + ok.h / 2, 0, 1) &
          HOST_UI_EVENT_CHANGED);
    CHECK(ui.mode == 0);
    CHECK(strcmp(ui.s[HOST_UI_SET_KEYMAP].text, "keys.map") == 0);
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "keymap = keys.map\n") != NULL);
    CHECK(strstr(buf, "# start\n") != NULL);

    /* Edit Cancel button discards input. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 1);
    host_ui_headless_char(&hb, '!');
    HostUiRect cancel;
    CHECK(host_ui_edit_button_rect(&ui, HOST_UI_EDIT_CANCEL, &cancel) == 1);
    CHECK(host_ui_headless_mouse(&hb, cancel.x + cancel.w / 2,
                                 cancel.y + cancel.h / 2, 0, 1) &
          HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 0);
    CHECK(strcmp(ui.s[HOST_UI_SET_KEYMAP].text, "keys.map") == 0);

    /* Clearing an optional path removes the prefs key and returns to default. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 1);
    while (ui.edit_len > 0)
        host_ui_headless_key(&hb, HOST_UI_KEY_BACKSPACE);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(ui.mode == 0);
    CHECK(ui.s[HOST_UI_SET_KEYMAP].text[0] == '\0');
    CHECK(ui.s[HOST_UI_SET_KEYMAP].source == HOST_UI_SRC_DEFAULT);
    CHECK(ui.s[HOST_UI_SET_KEYMAP].pending_restart == 1);
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "keymap =") == NULL);
    CHECK(strstr(buf, "# start\n") != NULL);
    CHECK(strstr(ctx.log, "[UI] cleared keymap source=prefs mode=restart-required") != NULL);
    const char *keymap_disp = host_ui_setting_value_text(&ui, HOST_UI_SET_KEYMAP,
                                                         buf, sizeof buf);
    CHECK(strcmp(keymap_disp, "(none)") == 0);

    /* Empty enhance text normalizes to "none". */
    CHECK(settings_goto(&ui, HOST_UI_SET_ENHANCE));
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    while (ui.edit_len > 0)
        host_ui_headless_key(&hb, HOST_UI_KEY_BACKSPACE);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(strcmp(ui.s[HOST_UI_SET_ENHANCE].text, "none") == 0);
    read_text(prefs, buf, sizeof buf);
    CHECK(strstr(buf, "enhance = none\n") != NULL);

    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ESCAPE) & HOST_UI_EVENT_CLOSED);
    remove(prefs);
}

static void test_cli_locked(void)
{
    HostUi ui;
    struct TestCtx ctx;
    ctx_reset(&ctx);
    const char *prefs = "locked_prefs.ini";
    const char *body = "# keep\nscale = auto\n";
    write_text(prefs, body);
    make_ui(&ui, &ctx, prefs);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_VOLUME, "42", HOST_UI_SRC_CLI) == 0);
    CHECK(host_ui_set_initial(&ui, HOST_UI_SET_SOUND, "none", HOST_UI_SRC_ENV) == 0);
    enum { W = 640, H = 350 };
    static uint8_t frame[W * H * 3];
    HostUiHeadless hb;
    host_ui_headless_init(&hb, &ui, frame, W, H);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_F9) & HOST_UI_EVENT_OPENED);
    CHECK(settings_goto(&ui, HOST_UI_SET_VOLUME));
    CHECK(ui.selected == HOST_UI_SET_VOLUME);
    int res = host_ui_headless_key(&hb, HOST_UI_KEY_LEFT);
    CHECK((res & HOST_UI_EVENT_CHANGED) == 0);
    CHECK(ui.s[HOST_UI_SET_VOLUME].i == 42);
    CHECK(ui.s[HOST_UI_SET_VOLUME].source == HOST_UI_SRC_CLI);
    CHECK(host_apply_volume_call.count == 0);
    CHECK(strstr(ui.status, "CLI") != NULL);
    CHECK(strstr(ctx.log, "[UI] locked id=volume source=cli") != NULL);
    char buf[1024];
    read_text(prefs, buf, sizeof buf);
    CHECK(strcmp(buf, body) == 0); /* locked edit did not touch prefs */

    CHECK(settings_goto(&ui, HOST_UI_SET_SOUND));
    CHECK(ui.selected == HOST_UI_SET_SOUND);
    res = host_ui_headless_key(&hb, HOST_UI_KEY_RIGHT);
    CHECK((res & HOST_UI_EVENT_CHANGED) == 0);
    CHECK(ui.s[HOST_UI_SET_SOUND].source == HOST_UI_SRC_ENV);
    CHECK(strstr(ctx.log, "[UI] locked id=sound source=env") != NULL);
    read_text(prefs, buf, sizeof buf);
    CHECK(strcmp(buf, body) == 0);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ESCAPE) & HOST_UI_EVENT_CLOSED);
    remove(prefs);
}

static void test_restart_decision(void)
{
    HostUi ui;
    struct TestCtx ctx;
    ctx_reset(&ctx);
    make_ui(&ui, &ctx, "restart_decision.ini");
    enum { W = 640, H = 350 };
    static uint8_t frame[W * H * 3];
    HostUiHeadless hb;
    host_ui_headless_init(&hb, &ui, frame, W, H);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_F9) & HOST_UI_EVENT_OPENED);

    /* Restart row via keyboard: End = Close row, Up = Restart row. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_END) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.selected == HOST_UI_ROW_CLOSE);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_UP) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.selected == HOST_UI_ROW_RESTART);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 2); /* HOST_UI_MODE_CONFIRM */
    CHECK(ui.confirm_choice == HOST_UI_CONFIRM_CANCEL);
    CHECK(strstr(ctx.log, "[UI] restart_confirm") != NULL);
    CHECK(ui.restart_requested == 0);
    CHECK(host_ui_take_restart_request(&ui) == 0);

    /* Default button is Cancel: Enter cancels, no restart request. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 0);
    CHECK(ui.restart_requested == 0);
    CHECK(strstr(ctx.log, "[UI] restart_cancelled") != NULL);

    /* Escape also cancels. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 2);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ESCAPE) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 0);
    CHECK(ui.restart_requested == 0);

    /* Reopen confirm, Right selects Restart, Enter confirms. */
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 2);
    CHECK(host_ui_headless_key(&hb, HOST_UI_KEY_RIGHT) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.confirm_choice == HOST_UI_CONFIRM_ACCEPT);
    int res = host_ui_headless_key(&hb, HOST_UI_KEY_ENTER);
    CHECK(res & HOST_UI_EVENT_RESTART_REQUESTED);
    CHECK(ui.restart_requested == 1);
    CHECK(strstr(ctx.log, "[UI] restart_requested") != NULL);
    CHECK(host_ui_take_restart_request(&ui) == 1);
    CHECK(ui.restart_requested == 0);
    CHECK(host_ui_take_restart_request(&ui) == 0);

    /* Mouse: click Restart row opens confirm; click Restart button confirms. */
    HostUiRect rr, br;
    CHECK(host_ui_row_rect(&ui, HOST_UI_ROW_RESTART, &rr) == 1);
    CHECK(host_ui_headless_mouse(&hb, rr.x + rr.w / 2, rr.y + rr.h / 2, 0, 1) &
          HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 2);
    CHECK(host_ui_confirm_button_rect(&ui, HOST_UI_CONFIRM_ACCEPT, &br) == 1);
    res = host_ui_headless_mouse(&hb, br.x + br.w / 2, br.y + br.h / 2, 0, 1);
    CHECK(res & HOST_UI_EVENT_RESTART_REQUESTED);
    CHECK(host_ui_take_restart_request(&ui) == 1);

    /* Clicking the rest of the modal does not dismiss or restart. */
    CHECK(host_ui_headless_mouse(&hb, rr.x + rr.w / 2, rr.y + rr.h / 2, 0, 1) &
          HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 2);
    CHECK(host_ui_headless_mouse(&hb, 1, 1, 0, 1) & HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 2);
    CHECK(ui.restart_requested == 0);

    /* Mouse Cancel button cancels. */
    HostUiRect bc;
    CHECK(host_ui_confirm_button_rect(&ui, HOST_UI_CONFIRM_CANCEL, &bc) == 1);
    CHECK(host_ui_headless_mouse(&hb, bc.x + bc.w / 2, bc.y + bc.h / 2, 0, 1) &
          HOST_UI_EVENT_HANDLED);
    CHECK(ui.mode == 0);
    CHECK(ui.restart_requested == 0);

    /* Close row via mouse closes overlay. */
    HostUiRect cr;
    CHECK(host_ui_row_rect(&ui, HOST_UI_ROW_CLOSE, &cr) == 1);
    CHECK(host_ui_headless_mouse(&hb, cr.x + cr.w / 2, cr.y + cr.h / 2, 0, 1) &
          HOST_UI_EVENT_CLOSED);
    CHECK(host_ui_is_open(&ui) == 0);
    remove("restart_decision.ini");
}

/* Copy, cut, paste and select all in the F9 edit dialog, on an in-memory
 * clipboard. */
static void test_edit_clipboard(void)
{
    HostUi ui;
    struct TestCtx ctx;
    HostClipboardMemory mem = { NULL, 0, 0, 0, 0 };
    HostClipboard clip = host_clipboard_memory(&mem);
    const unsigned ctrl = HOST_UI_MOD_CTRL;
    const char *prefs = "clipboard.ini";
    char buf[1024];
    ctx_reset(&ctx);
    write_text(prefs, "# keep\n");
    make_ui(&ui, &ctx, prefs);
    host_clipboard_use(&clip);

    /* Closed: every shortcut belongs to the guest and the clipboard is idle. */
    CHECK(host_ui_key_event_mods(&ui, HOST_UI_KEY_V, ctrl) == HOST_UI_EVENT_IGNORED);
    CHECK(host_ui_key_event_mods(&ui, HOST_UI_KEY_C, ctrl) == HOST_UI_EVENT_IGNORED);
    host_ui_key_event(&ui, HOST_UI_KEY_F9);
    /* In the list they are swallowed and do nothing. */
    CHECK(host_ui_key_event_mods(&ui, HOST_UI_KEY_V, ctrl) == HOST_UI_EVENT_HANDLED);
    CHECK(host_ui_key_event_mods(&ui, HOST_UI_KEY_X, ctrl) == HOST_UI_EVENT_HANDLED);
    CHECK(mem.gets == 0 && mem.sets == 0);

    ui.selected = HOST_UI_SET_ENHANCE;
    host_ui_key_event(&ui, HOST_UI_KEY_ENTER);
    CHECK(ui.mode == 1);
    host_clipboard_memory_set(&mem, "guest-trace\r\n", 13);
    CHECK(host_ui_key_event_mods(&ui, HOST_UI_KEY_V, ctrl) & HOST_UI_EVENT_HANDLED);
    CHECK(strcmp(ui.edit_buf, "guest-trace") == 0 && ui.edit_len == 11);
    CHECK(ui.field.note == HW_FIELD_NOTE_REJECTED);

    /* The note replaces the hint in the dialog. */
    static uint8_t f1[640 * 350 * 3], f2[640 * 350 * 3];
    host_ui_render_rgb(&ui, f1, 640, 350);
    ui.field.note = HW_FIELD_NOTE_NONE;
    host_pages_invalidate(host_ui_pages(&ui));
    host_ui_render_rgb(&ui, f2, 640, 350);
    CHECK(memcmp(f1, f2, sizeof f1) != 0);

    host_ui_key_event_mods(&ui, HOST_UI_KEY_A, ctrl);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_C, ctrl);
    CHECK(mem.len == 11 && strcmp(ui.edit_buf, "guest-trace") == 0);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_X, ctrl);
    CHECK(mem.len == 11 && ui.edit_len == 0);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_V, ctrl);
    CHECK(host_ui_key_event(&ui, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    read_text(prefs, buf, sizeof buf);
    CHECK(strcmp(buf, "# keep\nenhance = guest-trace\n") == 0);

    /* Pasted text is validated like typed text, and the error is shown. */
    host_ui_key_event(&ui, HOST_UI_KEY_ENTER);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_A, ctrl);
    host_clipboard_memory_set(&mem, "bad\nspec", 8);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_V, ctrl);
    CHECK(strcmp(ui.edit_buf, "badspec") == 0);
    CHECK(!(host_ui_key_event(&ui, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED));
    CHECK(ui.mode == 1 && ui.field.note == HW_FIELD_NOTE_NONE);
    CHECK(strstr(ui.status, "rejected by test") != NULL);

    /* Overlong text stops at the buffer, then hits the prefs limit. */
    static char big[5000];
    memset(big, 'q', sizeof big - 1);
    host_clipboard_memory_set(&mem, big, sizeof big - 1);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_A, ctrl);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_V, ctrl);
    CHECK(ui.edit_len == sizeof ui.edit_buf - 1 &&
          ui.field.note == HW_FIELD_NOTE_FULL);
    CHECK(!(host_ui_key_event(&ui, HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED));
    CHECK(strstr(ui.status, "too long") != NULL);

    /* A refused clipboard keeps the text. */
    mem.fail = 1;
    host_ui_key_event_mods(&ui, HOST_UI_KEY_A, ctrl);
    host_ui_key_event_mods(&ui, HOST_UI_KEY_X, ctrl);
    CHECK(ui.edit_len == sizeof ui.edit_buf - 1 &&
          ui.field.note == HW_FIELD_NOTE_CLIP_FAILED);
    host_ui_key_event(&ui, HOST_UI_KEY_ESCAPE);
    host_ui_key_event(&ui, HOST_UI_KEY_ESCAPE);
    CHECK(!host_ui_is_open(&ui));
    read_text(prefs, buf, sizeof buf);
    CHECK(strcmp(buf, "# keep\nenhance = guest-trace\n") == 0);
    host_clipboard_use(NULL);
    host_clipboard_memory_set(&mem, NULL, 0);
    remove(prefs);
}

int main(void)
{
    test_classification();
    test_prefs_update_file();
    test_init_and_sources();
    test_render_headless();
    test_hot_changes_and_persist();
    test_restart_required_and_text_edit();
    test_cli_locked();
    test_restart_decision();
    test_edit_clipboard();

    if (g_failures) {
        printf("host_ui selftest: FAILED %d/%d\n", g_failures, g_checks);
        return 1;
    }
    printf("host_ui selftest: OK (%d checks)\n", g_checks);
    return 0;
}
