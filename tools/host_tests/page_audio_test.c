/*
 * page_audio_test.c - the Output device page by keyboard and mouse, with a made
 * up device list.  The device logic itself is tested in audio_output_test.c.
 *
 * host-test-sources: src/recomp/host/host_palette.c
 * host-test-sources: src/recomp/host/device_volumes.c
 * host-test-sources: src/recomp/host_ui.c src/recomp/host/host_pages.c
 * host-test-sources: src/recomp/host/host_widgets.c src/recomp/host/host_text.c
 * host-test-sources: src/recomp/host/host_settings.c src/recomp/host/host_clipboard.c
 * host-test-sources: src/recomp/host/page_audio.c
 * host-test-sources: src/recomp/host/host_speech.c src/recomp/host/host_osd.c
 */
#include "host_test.h"
#include "speaks.h"
#include "layout_audit.h"
#include "recomp/host/page_audio.h"
#include "recomp/audio_output.h"
#include "settings_stubs.h"

#define A_ID "{0.0.1}.{aaaa} Headphones"
#define B_ID "{0.0.1}.{bbbb} Speakers"
static const char PREFS[] = "page_audio.ini";

static HostUi g_ui;
static AudioDevice g_dev[AUDIO_DEVICES_MAX];
static int g_devs, g_scans, g_tones;
static AudioOutputStatus g_status;

int audio_output_devices(AudioDevice *out, int max)
{
    g_scans++;
    for (int i = 0; i < g_devs && i < max; i++) out[i] = g_dev[i];
    return g_devs;
}
int audio_output_find(const AudioDevice *list, int n, const char *text)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i].id, text) || !strcmp(list[i].name, text)) return i;
    return -1;
}
void audio_output_status(AudioOutputStatus *out) { *out = g_status; }

static int on_tone(void *user, int speaker)
{
    (void)user;
    g_tones += !speaker;
    return 1;
}

static void device(int i, const char *id)
{
    memset(&g_dev[i], 0, sizeof g_dev[i]);
    snprintf(g_dev[i].id, sizeof g_dev[i].id, "%s", id);
    snprintf(g_dev[i].name, sizeof g_dev[i].name, "%s", audio_output_text_name(id));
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
    static uint8_t rgb[1280 * 700 * 3];
    memset(rgb, 0, sizeof rgb);
    CHECK(host_ui_render_rgb(&g_ui, rgb, w, h) == 1);
    layout_check(&g_ui.pages, "output device");
}

static void open_page(const char *text, HostUiSource source, int w, int h)
{
    HostUiHost host;
    memset(&host, 0, sizeof host);
    host.prefs_path = PREFS;
    host.test_tone = on_tone;
    FILE *f = fopen(PREFS, "wb");
    if (!f) exit(2);
    fputs("# x\n", f);
    fclose(f);
    settings_stubs_reset();
    host_ui_init(&g_ui, &host);
    CHECK(host_audio_page_register(&g_ui) == 0);
    host_ui_set_initial(&g_ui, HOST_UI_SET_AUDIO_DEVICE, text, source);
    host_ui_set_client_size(&g_ui, w, h);
    key(HOST_UI_KEY_F9);
    CHECK(settings_goto(&g_ui, HOST_UI_SET_AUDIO_DEVICE));
    key(HOST_UI_KEY_ENTER);
    CHECK(host_pages_is_top(&g_ui.pages, HOST_UI_PAGE_AUDIO));
    draw(w, h);
    SPEAKS(&g_ui.pages, HOST_UI_PAGE_AUDIO, "Output device|Now playing on|Enter use");
    key(HOST_UI_KEY_TAB);                   /* a button has the keyboard, not the row */
    SPEAKS(&g_ui.pages, HOST_UI_PAGE_AUDIO, "Output device. Play test tone, button");
    CHECK(!strstr(g_spoken, "chosen, "));
    key(HOST_UI_KEY_BACKTAB);
}

static int click(HwRect r)
{
    host_ui_mouse_move(&g_ui, r.x + r.w / 2, r.y + r.h / 2);
    int res = host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + r.h / 2, 0, 1);
    host_ui_mouse_button(&g_ui, r.x + r.w / 2, r.y + r.h / 2, 0, 0);
    return res;
}

static void test_keyboard(void)
{
    char buf[256];
    open_page("", HOST_UI_SRC_DEFAULT, 640, 350);
    /* The current choice again: nothing to save. */
    key(HOST_UI_KEY_ENTER);
    CHECK(!strcmp(prefs(), "# x\n") && !host_apply_audio_device_call.count);
    key(HOST_UI_KEY_DOWN);
    CHECK(!strcmp(prefs(), "# x\n"));       /* moving does not choose */
    CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(!strcmp(prefs(), "# x\naudio_device = " A_ID "\n"));
    CHECK(host_apply_audio_device_call.count == 1 && !host_ui_restart_needed(&g_ui));
    CHECK(strstr(g_ui.status, "Headphones") && !strchr(g_ui.status, '{'));
    /* The settings row shows the name without the id. */
    CHECK(!strcmp(host_ui_setting_value_text(&g_ui, HOST_UI_SET_AUDIO_DEVICE, buf,
                                             sizeof buf), "Headphones"));
    key(HOST_UI_KEY_HOME);
    CHECK(key(HOST_UI_KEY_SPACE) & HOST_UI_EVENT_CHANGED);
    CHECK(!strcmp(prefs(), "# x\n") && host_apply_audio_device_call.count == 2);
    CHECK(!strstr(g_ui.status, "restart"));
    CHECK(!strcmp(host_ui_setting_value_text(&g_ui, HOST_UI_SET_AUDIO_DEVICE, buf,
                                             sizeof buf), "system default"));

    int scans = g_scans;
    host_ui_char_event(&g_ui, 'r');
    CHECK(g_scans == scans + 1);
    host_ui_char_event(&g_ui, 't');
    CHECK(g_tones == 1 && g_ui.status[0]);
    key(HOST_UI_KEY_ESCAPE);
    CHECK(host_ui_is_open(&g_ui) && !g_ui.status[0] &&
          g_ui.selected == HOST_UI_SET_AUDIO_DEVICE);
    scans = g_scans;
    host_audio_page_refresh();
    CHECK(g_scans == scans);                /* closed: no work */
}

static void test_mouse(int w, int h)
{
    HwRect r;
    open_page("", HOST_UI_SRC_DEFAULT, w, h);
    /* The settings row opens it by mouse too, instead of a text field. */
    key(HOST_UI_KEY_ESCAPE);
    CHECK(host_ui_row_rect(&g_ui, HOST_UI_SET_AUDIO_DEVICE, &r));
    click(r);
    CHECK(host_pages_is_top(&g_ui.pages, HOST_UI_PAGE_AUDIO));
    CHECK(host_audio_page_row(2, &r));
    CHECK(r.x >= 0 && r.y >= 0 && r.x + r.w <= w && r.y + r.h <= h);
    CHECK(click(r) & HOST_UI_EVENT_CHANGED);
    CHECK(strstr(prefs(), "audio_device = " B_ID "\n") != NULL);
    draw(w, h);
    int tones = g_tones;
    CHECK(host_audio_page_button(HOST_AUDIO_BUTTON_TONE, &r));
    click(r);
    CHECK(g_tones == tones + 1);
    CHECK(host_audio_page_button(HOST_AUDIO_BUTTON_BACK, &r));
    CHECK(r.x + r.w <= w && r.y + r.h <= h);
    click(r);
    CHECK(!host_pages_is_open(&g_ui.pages, HOST_UI_PAGE_AUDIO));
    CHECK(!host_audio_page_row(3, &r) && !host_audio_page_row(-1, &r) &&
          !host_audio_page_button(HOST_AUDIO_BUTTONS, &r));
}

/* A chosen device that is not there stays in the list and stays chosen. */
static void test_missing(void)
{
    HwRect r;
    g_status.fallback = 1;
    open_page("{0.0.1}.{cccc} USB headset", HOST_UI_SRC_PREFS, 640, 350);
    CHECK(host_audio_page_row(3, &r) && !host_audio_page_row(4, &r));
    CHECK(key(HOST_UI_KEY_ENTER) == HOST_UI_EVENT_HANDLED);     /* row 3 is current */
    CHECK(!strcmp(prefs(), "# x\n"));

    /* It is plugged in while the page is open. */
    device(2, "{0.0.1}.{cccc} USB headset");
    g_devs = 3;
    g_status.fallback = 0;
    host_audio_page_refresh();
    CHECK(host_audio_page_row(3, &r) && !host_audio_page_row(4, &r));
    draw(640, 350);

    /* Fewer devices than the selected row. */
    g_devs = 1;
    open_page("", HOST_UI_SRC_DEFAULT, 640, 350);
    g_devs = 2;
    host_audio_page_refresh();
    key(HOST_UI_KEY_END);
    g_devs = 0;
    host_audio_page_refresh();
    draw(640, 350);
    CHECK(key(HOST_UI_KEY_ENTER) == HOST_UI_EVENT_HANDLED);
    CHECK(!strcmp(prefs(), "# x\n"));

    /* Another device appears above the selected one: Enter means the same one. */
    device(0, B_ID);
    g_devs = 1;
    open_page("", HOST_UI_SRC_DEFAULT, 640, 350);
    key(HOST_UI_KEY_DOWN);
    device(0, A_ID);
    device(1, B_ID);
    g_devs = 2;
    host_audio_page_refresh();
    CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(strstr(prefs(), "audio_device = " B_ID "\n") != NULL);
    /* Its device goes: back to the current choice, not to a neighbour. */
    open_page("", HOST_UI_SRC_DEFAULT, 640, 350);
    key(HOST_UI_KEY_END);
    g_devs = 1;
    host_audio_page_refresh();
    CHECK(key(HOST_UI_KEY_ENTER) == HOST_UI_EVENT_HANDLED && !strcmp(prefs(), "# x\n"));

    /* A driver without a list, and no sound at all. */
    g_devs = -1;
    g_status.open = 0;
    host_audio_page_refresh();
    draw(640, 350);
    CHECK(host_audio_page_row(0, &r) && !host_audio_page_row(1, &r));
    g_devs = 2;
    g_status.open = 1;
}

static void test_locked(void)
{
    open_page("Speakers", HOST_UI_SRC_CLI, 640, 350);
    key(HOST_UI_KEY_HOME);
    CHECK(key(HOST_UI_KEY_ENTER) == HOST_UI_EVENT_HANDLED);
    CHECK(g_ui.status_is_error && !strcmp(prefs(), "# x\n"));
    CHECK(!host_apply_audio_device_call.count);
    CHECK(!strcmp(g_ui.s[HOST_UI_SET_AUDIO_DEVICE].text, "Speakers"));
}

static void test_many(void)
{
    HwRect r;
    for (int i = 0; i < AUDIO_DEVICES_MAX; i++) {
        char id[64];
        snprintf(id, sizeof id, "{%d} Device %d", i, i);
        device(i, id);
    }
    g_devs = AUDIO_DEVICES_MAX;
    open_page("{gone} Old", HOST_UI_SRC_PREFS, 320, 200);
    key(HOST_UI_KEY_END);
    CHECK(host_audio_page_row(AUDIO_DEVICES_MAX + 1, &r) && !host_audio_page_row(0, &r));
    draw(320, 200);
    key(HOST_UI_KEY_UP);
    CHECK(key(HOST_UI_KEY_ENTER) & HOST_UI_EVENT_CHANGED);
    CHECK(strstr(prefs(), "audio_device = {63} Device 63\n") != NULL);
}

int main(void)
{
    device(0, A_ID);
    device(1, B_ID);
    g_devs = 2;
    g_status.enabled = g_status.open = 1;
    g_status.rate = 44100;
    g_status.frames = 512;
    g_status.buffers = 4;
    snprintf(g_status.backend, sizeof g_status.backend, "winmm");
    test_keyboard();
    test_mouse(640, 350);
    test_mouse(1280, 700);
    test_mouse(320, 200);
    test_missing();
    test_locked();
    test_many();
    remove(PREFS);
    return ht_finish("page_audio");
}
